#pragma once
//
// mgfx/scene/SceneHandle.h — RAII container for an adopted scene's GPU resources.
//
// ─── MENTAL MODEL ──────────────────────────────────────────────────────────
// `Engine::adopt(const Scene&) → SceneHandle` is the single transactional
// bridge from a CPU-side `scene::Scene` (produced by any
// `IAssetFormatLoader`) to live engine resources. The handle owns:
//
//   * one image reference per `scene::TextureSource`; immutable prepared
//     payloads may share a device-generation-local `vk::Image` with another
//     SceneHandle, while the handle still owns its reference
//   * one `MaterialHandle` per `scene::MaterialDef`      (engine material slot)
//   * one `vk::Mesh` per `scene::MeshData`               (vertex + index buffers)
//   * immutable opaque static batches referencing one device-local instance
//     buffer, plus a flat `objects` list retaining source/dynamic replay facts
//     for translucent and skinned paths
//   * an optional reclaimable joint-palette lease for skinned objects
//
// Destroying the handle releases the textures + meshes and correctly releases
// the engine's material handles from the MaterialLibrary via `releaseMaterial`.
//
// `lights` is **not** auto-applied. mGFX's `LightSourceRegistry` is a
// fixed 16-slot snapshot owned by the caller; merging scene-authored
// lights with caller-authored ones is a policy the caller must make
// explicitly. The handle exposes the lights as a separate vector for
// the caller to copy into their registry slots before
// `Engine::setLights(reg)`.
//
// `atmosphereAuthored` is propagated from `Scene::atmosphereAuthored`;
// the caller decides whether to call `Engine::setAtmosphere(handle.atmosphere)`.
//
// Replay shape (the canonical caller pattern):
//
//     SceneHandle scn = engine.adopt(loadedScene);
//     // ... merge scn.lights into your LightSourceRegistry, setLights ...
//     engine.runFrame(cam, [&](Drawable& d){
//         scene::drawSceneHandle(d, scn);  // declared in SceneDraw.h
//     });
//
// `SceneDraw.h` is intentionally separate from this ownership header so a
// SceneHandle remains a renderer-value/RAII type without depending on Drawable.
// The replay helper carries skinning and translucency semantics into DrawQueue
// consistently for product code and demos.
//
// Thread-safety: `Engine::adopt()` is an owner-thread publication transaction.
// CPU preparation/upload recording may fan out through the engine TaskGraph,
// but publication is serialized only after all workers quiesce and one transfer
// batch is complete. Once returned, the
// handle is read-only — the caller can hand it across threads freely.
// ───────────────────────────────────────────────────────────────────────────

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include "mgfx/pbr/Atmosphere.h"
#include "mgfx/pbr/Light.h"
#include "mgfx/vk/Mesh.h"
#include "mgfx/MaterialLibrary.h"
#include "mgfx/scene/JointMatrixArena.h"
#include "mgfx/scene/SceneReplayData.h"
#include "mgfx/scene/TextureSamplingFacts.h"
#include "mgfx/scene/MaterialTextureAssignments.h"
#include "mgfx/scene/TextureContentFacts.h"

namespace mgfx::vk { class Image; class Mesh; class Buffer; }

namespace mgfx {

// Pre-declared in Engine.h; opaque material slot index.
using MaterialHandle = std::uint32_t;

namespace scene {

struct SceneHandle {
    // ─── Owned GPU resources ─────────────────────────────────────────────
    std::shared_ptr<std::vector<std::shared_ptr<vk::Image>>> textures;   // one per Scene::textures
    TextureSamplingFacts textureSampling{}; // Immutable post-adoption slot facts.
    // Bounded immutable CPU snapshot; shared copies never retain native owners.
    std::shared_ptr<const MaterialTextureAssignments> materialTextureAssignments;
    std::shared_ptr<const TextureContentFacts> textureContent;
    std::vector<MaterialHandle>             materials;  // one per Scene::materials
    std::vector<MaterialHandle>             domainArrayMaterials; // Coalesced 2D_ARRAY domain materials.
    std::vector<std::unique_ptr<vk::Mesh>>  meshes;     // one per Scene::meshes

    // Immutable opaque scene instances are compacted at adoption time into one
    // device-local vertex buffer. Compatible mesh/material populations are
    // spatially zoned only when their aggregate culling bound becomes coarse;
    // StaticBatch entries reference the resulting slices. Frame replay therefore
    // avoids memcpy of adopted transforms while retaining useful per-batch bounds
    // for the existing GPU culling path. The buffer remains scene-owned and
    // participates in the same transfer/acquire publication transaction as mesh
    // vertex/index buffers.
    std::shared_ptr<vk::Buffer> staticInstanceBuffer;
    bool staticInstancesAffine64 = false;

    using StaticBatch = StaticReplayBatch;
    std::vector<StaticBatch> staticOpaqueBatches;

    [[nodiscard]] MaterialHandle effectiveStaticBatchMaterial(const StaticBatch& batch) const noexcept {
        if (batch.domainArrayMaterialIndex != StaticBatch::kNoDomainArrayMaterial &&
            batch.domainArrayMaterialIndex < domainArrayMaterials.size()) {
            return domainArrayMaterials[batch.domainArrayMaterialIndex];
        }
        return materials[batch.materialIndex];
    }

    [[nodiscard]] bool hasDomainArrayStaticBatches() const noexcept {
        for (const auto& batch : staticOpaqueBatches) {
            if (batch.affine64 &&
                batch.domainArrayMaterialIndex != StaticBatch::kNoDomainArrayMaterial) {
                return true;
            }
        }
        return false;
    }

    // ─── Source/dynamic replay entries ───────────────────────────────────
    // One `Object` per resolved Scene::objects entry is retained for stable
    // diagnostics/source identity. Ordinary opaque/non-skinned entries are
    // marked staticBatched and skipped by legacy replay; translucent/skinned
    // entries continue to carry the CPU facts needed for their dynamic path.
    using Object = SceneReplayObject;
    // Retained objects are strictly ordered by sourceObjectIndex.
    std::vector<Object> objects;

    [[nodiscard]] std::span<const Object> objectsInSourceRange(
        std::size_t first, std::size_t count) const noexcept {
        return mgfx::scene::objectsInSourceRange(objects, first, count);
    }

    // Borrowed from the adopting Engine, which must outlive its scene handles.
    // Moving the handle transfers responsibility for releasing these references.
    mgfx::MaterialLibrary* m_matLib = nullptr;

    SceneHandle() {
        textures = std::make_shared<std::vector<std::shared_ptr<vk::Image>>>();
    }
    ~SceneHandle() {
        if (m_matLib) {
            for (auto h : materials) {
                m_matLib->releaseMaterial(h);
            }
            for (auto h : domainArrayMaterials) {
                m_matLib->releaseMaterial(h);
            }
        }
    }
    SceneHandle(SceneHandle&& other) noexcept
        : textures(std::move(other.textures))
        , textureSampling(other.textureSampling)
        , materialTextureAssignments(std::move(other.materialTextureAssignments))
        , textureContent(std::move(other.textureContent))
        , materials(std::move(other.materials))
        , domainArrayMaterials(std::move(other.domainArrayMaterials))
        , meshes(std::move(other.meshes))
        , staticInstanceBuffer(std::move(other.staticInstanceBuffer))
        , staticInstancesAffine64(other.staticInstancesAffine64)
        , staticOpaqueBatches(std::move(other.staticOpaqueBatches))
        , objects(std::move(other.objects))
        , m_matLib(other.m_matLib)
        , lights(std::move(other.lights))
        , atmosphere(std::move(other.atmosphere))
        , atmosphereAuthored(other.atmosphereAuthored)
        , failedTextureDecodes(other.failedTextureDecodes)
        , jointPalette(std::move(other.jointPalette))
        , jointOffset(other.jointOffset)
        , numJoints(other.numJoints) {
        other.m_matLib = nullptr;
        other.staticInstancesAffine64 = false;
        other.textureSampling = {};
        other.jointOffset = 0;
        other.numJoints = 0;
    }
    SceneHandle& operator=(SceneHandle&& other) noexcept {
        if (this != &other) {
            if (m_matLib) {
                for (auto h : materials) {
                    m_matLib->releaseMaterial(h);
                }
                for (auto h : domainArrayMaterials) {
                    m_matLib->releaseMaterial(h);
                }
            }
            textures = std::move(other.textures);
            textureSampling = other.textureSampling;
            materialTextureAssignments = std::move(other.materialTextureAssignments);
            textureContent = std::move(other.textureContent);
            materials = std::move(other.materials);
            domainArrayMaterials = std::move(other.domainArrayMaterials);
            meshes = std::move(other.meshes);
            staticInstanceBuffer = std::move(other.staticInstanceBuffer);
            staticInstancesAffine64 = other.staticInstancesAffine64;
            staticOpaqueBatches = std::move(other.staticOpaqueBatches);
            objects = std::move(other.objects);
            lights = std::move(other.lights);
            atmosphere = std::move(other.atmosphere);
            atmosphereAuthored = other.atmosphereAuthored;
            failedTextureDecodes = other.failedTextureDecodes;
            jointPalette = std::move(other.jointPalette);
            jointOffset = other.jointOffset;
            numJoints = other.numJoints;
            m_matLib = other.m_matLib;
            other.m_matLib = nullptr;
            other.staticInstancesAffine64 = false;
            other.textureSampling = {};
            other.jointOffset = 0;
            other.numJoints = 0;
        }
        return *this;
    }

    // ─── Caller-managed inputs (copied through from Scene) ───────────────
    std::vector<pbr::LightDescriptor> lights;     // not auto-applied; see header notes
    pbr::Atmosphere                   atmosphere{};
    bool                              atmosphereAuthored = false;

    // Diagnostics
    std::uint32_t failedTextureDecodes = 0;

    // Skinning. The lease makes the engine-global shader offset reclaimable
    // when this scene generation is retired. offset/count remain cached here
    // because draw replay needs them without reaching back into the arena.
    JointPaletteLease jointPalette;
    std::uint32_t jointOffset = 0;
    std::uint32_t numJoints = 0;
};

}  // namespace scene
}  // namespace mgfx
