#include "render/DojoForestAstraRoom.h"
#include "render/forest/astra/AstraBiome.h"
#include "render/forest/astra/AstraEcology.h"
#include "render/forest/astra/CanopyLeafKit.h"
#include "mgfx/math/Bounds.h"

namespace mdojo {

namespace {

// Slice 77 — Forest Lichtung 02 Astra shadow-caster discipline.
// The single Mobile cascade is dominated by ShadowPass vertex work from the
// thousands of tiny canopy leaf diamonds and from ferns far outside the
// viewer's shadow footprint. Trunks/boughs, boulders, flower stems and inner
// ferns keep casting; only ShadowPass submission changes — every split keeps
// the main-pass geometry, materials and wind sway identical; every leaf/fern
// instance still renders exactly once in the main pass.
void applyAstraShadowCasterDiscipline(mgfx::scene::Scene& scene,
                                      const forest::astra::AstraRenderBudget& budget) {
    const std::size_t sourceObjectCount = scene.objects.size();
    const float fernRadius = static_cast<float>(budget.fernShadowCasterRadius);
    const float fernRadiusSq = fernRadius * fernRadius;
    for (std::size_t oi = 0; oi < sourceObjectCount; ++oi) {
        // NOTE: push_back below invalidates references; always re-index.
        if (!scene.objects[oi].castShadows) continue;
        const auto surface = scene.objects[oi].metadata.find("mdojo:surface");
        if (surface == scene.objects[oi].metadata.end()) continue;

        if (surface->second == "forest.canopy" && budget.canopyShadowLeafStride > 1u) {
            auto shadowFree = forest::astra::splitLeafShadowCasters(
                scene.meshes[scene.objects[oi].mesh], budget.canopyShadowLeafStride);
            if (shadowFree.vertices.empty()) continue;
            auto twin = scene.objects[oi];
            twin.name += "-shadow-free";
            twin.castShadows = false;
            twin.mesh = static_cast<mgfx::scene::MeshIndex>(scene.meshes.size());
            scene.meshes.push_back(std::move(shadowFree));
            scene.objects.push_back(std::move(twin));
            continue;
        }

        if (surface->second == "forest.foliage" &&
            scene.objects[oi].name.starts_with("forest-lichtung/ferns-v")) {
            auto& src = scene.objects[oi];
            const std::size_t n = src.instanceTransforms.size();
            const bool tints = src.instanceTints.size() == n;
            const bool pbr = src.instancePbrOverrides.size() == n;
            auto twin = src;
            twin.name += "-shadow-free";
            twin.castShadows = false;
            twin.instanceTransforms.clear();
            twin.instanceTints.clear();
            twin.instancePbrOverrides.clear();
            std::vector<mgfx::math::mat4> nearT;
            std::vector<mgfx::math::vec4> nearTint, nearPbr;
            for (std::size_t i = 0; i < n; ++i) {
                const auto& m = src.instanceTransforms[i];
                const float d2 = m[3].x * m[3].x + m[3].z * m[3].z;
                const bool caster = d2 <= fernRadiusSq;
                (caster ? nearT : twin.instanceTransforms).push_back(m);
                if (tints) (caster ? nearTint : twin.instanceTints).push_back(src.instanceTints[i]);
                if (pbr) (caster ? nearPbr : twin.instancePbrOverrides).push_back(src.instancePbrOverrides[i]);
            }
            if (twin.instanceTransforms.empty()) continue; // every fern is near
            if (nearT.empty()) { src.castShadows = false; continue; } // every fern is far
            src.instanceTransforms = std::move(nearT);
            if (tints) src.instanceTints = std::move(nearTint);
            if (pbr) src.instancePbrOverrides = std::move(nearPbr);
            scene.objects.push_back(std::move(twin));
        }
    }
}

} // namespace

DojoForestAstraBuildResult buildDojoForestAstraRoom(const DojoSceneProfile& profile) {
    const auto cfg = forest::astra::biomeForProfile(profile);
    forest::ForestWorldField field(cfg.worldField);
    DojoForestAstraBuildResult out;
    out.ecology = forest::astra::generateEcology(field,cfg.scatter);
    auto built = forest::buildForestBotanyScene(field,out.ecology,cfg.botany);
    out.stats = built.stats;
    out.roomScene = std::move(built.scene);
    for (auto& mesh : out.roomScene.meshes)
        if (mesh.name.starts_with("forest-tree-canopy-proto-"))
            forest::astra::replaceCrownWithLeaves(mesh, cfg.seed + static_cast<unsigned>(mesh.name.back()));
    applyAstraShadowCasterDiscipline(out.roomScene, profile.astraBudget);
    for (auto& material : out.roomScene.materials) {
        material.normalScale = 0.18f;
        if (material.name == "forest-canopy-foliage") {
            // Small opaque crown leaves read through silhouette and orientation.
            // An absent map lets CorePbr skip the normal fetch and tangent frame;
            // reducing normalScale alone still pays for both. Keep near plants mapped.
            material.normal = mgfx::scene::kNoTexture;
        }
        if (material.name == "forest-granite-moss-boulder") {
            material.specularWeight = 0.07f;
            material.roughnessFactor = 0.95f;
        }
    }
    out.stats.totalVertices = out.stats.totalTriangles = 0;
    out.shadowCasterTriangles = 0;
    for (const auto& object : out.roomScene.objects) {
        const auto& mesh = out.roomScene.meshes[object.mesh];
        const auto count = std::max<std::size_t>(1, object.instanceTransforms.size());
        out.stats.totalVertices += mesh.vertices.size() * count;
        out.stats.totalTriangles += mesh.indices.size() / 3 * count;
        if (object.castShadows)
            out.shadowCasterTriangles += mesh.indices.size() / 3 * count;
    }
    auto& flowers = out.blossomScene;
    flowers.sourceFormat = "PROCEDURAL";
    // Only emitted corollas need a dynamic resource table. Prepared payloads
    // remain shared immutable values; stems stay in static root batches.
    auto& objects = out.roomScene.objects;
    std::size_t staticCount = 0;
    for (std::size_t oi = 0; oi < objects.size(); ++oi) {
        auto& object = objects[oi];
        const auto tag = object.metadata.find("mdojo:surface");
        if (tag == object.metadata.end() || tag->second != "forest.flower.corolla") {
            // Stable in-place compaction preserves draw order without shifting
            // the remaining objects every time a corolla leaves the room.
            if (staticCount != oi) objects[staticCount] = std::move(object);
            ++staticCount;
            continue;
        }
        if (flowers.objects.empty()) {
            flowers.textures = out.roomScene.textures;
            flowers.materials = out.roomScene.materials;
        }
        AstraFlowerBatch batch;
        batch.meshIndex = static_cast<std::uint32_t>(flowers.meshes.size());
        batch.materialIndex = object.material;
        batch.roots = std::move(object.instanceTransforms);
        // The shared kit emits variant 0 then 1; retain its exact instance order.
        const unsigned variant = static_cast<unsigned>(object.name.back() - '0');
        for (const auto& f : out.ecology.flowers)
            if (f.variantId % 2u == variant) batch.seeds.push_back(f.seed);
        const auto& protoMesh = out.roomScene.meshes[object.mesh];
        if (!protoMesh.vertices.empty() && !batch.roots.empty()) {
            mgfx::math::vec3 bMin(protoMesh.vertices[0].position);
            mgfx::math::vec3 bMax(protoMesh.vertices[0].position);
            for (const auto& v : protoMesh.vertices) {
                bMin = glm::min(bMin, v.position);
                bMax = glm::max(bMax, v.position);
            }
            const mgfx::math::vec3 protoCenter = 0.5f * (bMin + bMax);
            float protoRadius = 0.0f;
            for (const auto& v : protoMesh.vertices) {
                protoRadius = std::max(protoRadius, glm::length(v.position - protoCenter));
            }
            const mgfx::math::BoundingSphere meshSphere{protoCenter, protoRadius};
            for (std::size_t ri = 0; ri < batch.roots.size(); ++ri) {
                const auto instSphere =
                    mgfx::math::transformBoundingSphereWithWindSway(
                        meshSphere, batch.roots[ri], true);
                if (!batch.hasBounds) {
                    batch.localBounds = instSphere;
                    batch.hasBounds = true;
                } else {
                    batch.localBounds =
                        mgfx::math::mergeBoundingSpheres(batch.localBounds, instSphere);
                }
            }
        }
        flowers.meshes.push_back(std::move(out.roomScene.meshes[object.mesh]));
        // Keep a resource-only prototype object so the ordinary adoption and
        // validation path owns mesh/material lifetimes. It is never replayed.
        auto prototype = std::move(object);
        prototype.mesh = static_cast<mgfx::scene::MeshIndex>(batch.meshIndex);
        prototype.instanceTransforms.clear();
        prototype.instanceTints.clear();
        prototype.instancePbrOverrides.clear();
        flowers.objects.push_back(std::move(prototype));
        out.blossoms.push_back(std::move(batch));
    }
    objects.resize(staticCount);
    // Remove moved-from meshes and remap static objects before scene validation.
    // Build indices before applying them: each object still names the old table.
    // This keeps compaction O(meshes + objects), with only an integer-map scratch.
    std::vector<mgfx::scene::MeshIndex> meshRemap(out.roomScene.meshes.size(),
                                              mgfx::scene::kInvalidIndex);
    std::size_t meshCount = 0;
    for (std::size_t old = 0; old < out.roomScene.meshes.size(); ++old) {
        auto& mesh = out.roomScene.meshes[old];
        if (mesh.vertices.empty()) continue;
        meshRemap[old] = static_cast<mgfx::scene::MeshIndex>(meshCount);
        if (meshCount != old) out.roomScene.meshes[meshCount] = std::move(mesh);
        ++meshCount;
    }
    out.roomScene.meshes.resize(meshCount);
    for (auto& object : objects) object.mesh = meshRemap[object.mesh];
    return out;
}

DojoVisualProfile dojoForestAstraVisualProfile() {
    DojoVisualProfile p{};
    p.exposure = 1.0f;
    p.atmosphere.horizonTint = {0.48f,0.57f,0.48f};
    p.atmosphere.zenithTint = {0.30f,0.43f,0.49f};
    p.atmosphere.groundTint = {0.10f,0.15f,0.075f};
    p.atmosphere.worldRadiance = 0.40f;
    p.atmosphere.auroraStrength = 0;
    p.lights[0].kind = mgfx::pbr::LightKind::Directional;
    p.lights[0].positionOrDirection = {0.36f,-0.68f,-0.64f};
    p.lights[0].color = {1.0f,0.95f,0.83f};
    p.lights[0].radiance = 2.0f;
    p.lights[0].label = "astra-soft-daylight";
    p.lights[1].kind = mgfx::pbr::LightKind::Directional;
    p.lights[1].positionOrDirection = {-0.42f,-0.72f,0.55f};
    p.lights[1].color = {0.63f,0.76f,0.79f};
    p.lights[1].radiance = 1.25f;
    p.lights[1].label = "astra-canopy-fill";
    return p;
}

} // namespace mdojo
