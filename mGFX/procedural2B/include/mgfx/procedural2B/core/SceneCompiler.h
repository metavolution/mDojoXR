#pragma once

// Unified `Procedural 2B -> mgfx::scene::Scene` Compiler (`SceneCompiler`).
//
// Translates high-level procedural geometry, Toksvig-filtered texture payloads,
// 3-class semantic materials, GPU instance batches, and L3 living emissive
// phase channels into a strictly validated `mgfx::scene::Scene` + deterministic
// `ContentReceipt` ready for `Engine::adopt(...)`.

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "mgfx/math/Types.h"
#include "mgfx/pbr/Atmosphere.h"
#include "mgfx/pbr/Light.h"
#include "mgfx/procedural2B/core/Proc2BTypes.h"
#include "mgfx/procedural2B/core/CompilerAdmissionPolicy.h"
#include "mgfx/procedural2B/core/QualityBudgetMatrix.h"
#include "mgfx/procedural2B/core/SpatialKeepoutField.h"
#include "mgfx/scene/AssetValidation.h"
#include "mgfx/scene/Scene.h"
#include "mgfx/scene/TexturePayload.h"

namespace mgfx::procedural2B {

struct SemanticMaterialSpec {
    std::string name;
    SemanticMaterialRole role = SemanticMaterialRole::PrimaryDielectric;

    math::vec4 baseColorFactor{1.0f};
    float metallicFactor = 0.0f;
    float roughnessFactor = 0.65f;
    math::vec3 emissiveFactor{0.0f};
    float emissiveStrength = 1.0f;
    float normalScale = 1.0f;
    float occlusionStrength = 1.0f;

    scene::TextureIndex baseColorTex = scene::kNoTexture;
    scene::TextureIndex metallicRoughnessTex = scene::kNoTexture;
    scene::TextureIndex normalTex = scene::kNoTexture;
    scene::TextureIndex occlusionTex = scene::kNoTexture;
    scene::TextureIndex emissiveTex = scene::kNoTexture;

    // Optional ExtendedPbr hero lobes (automatically tiered by `SceneCompiler`
    // according to `ResolvedProc2BBudget::maxExtendedPbrMaterials`):
    float clearcoat = 0.0f;
    float clearcoatRoughness = 0.06f;
    float iridescenceFactor = 0.0f;
    float iridescenceIor = 1.32f;
    float iridescenceThicknessMin = 140.0f;
    float iridescenceThicknessMax = 420.0f;
    float anisotropyStrength = 0.0f;
    float anisotropyRotation = 0.0f;
    math::vec3 sheenColorFactor{0.0f};
    float sheenRoughnessFactor = 0.0f;

    bool doubleSided = false;
    bool preferOpaqueUnlit = false; // Opt-in for pure self-luminous untextured primitives (e.g. distant star gems)
    scene::AlphaMode alphaMode = scene::AlphaMode::Opaque;
    float alphaCutoff = 0.5f;
};

struct LivingObjectBinding {
    std::size_t objectIndex = 0;
    LivingPhaseChannel channel{};
};

// Actual representation chosen after any bounded, typed admission retries.
// Absent for legacy producers that do not report a successor representation.
struct DomainRealization {
    std::uint32_t secondaryRadialSegments = 0;
    std::uint32_t patternTileResolution = 0;
    std::uint32_t degradationStep = 0;
    float maxChordError = 0.0f;
    float secondaryLeafFraction = 1.0f;
    bool microdetailEnabled = false;
    std::vector<AdmissionFailure> retryReasons;
};

struct CompiledWorld {
    scene::Scene scene;
    ContentReceipt receipt;
    scene::ValidationReport validation;
    std::vector<LivingObjectBinding> livingObjects;
    std::optional<DomainRealization> realization;
};

class SceneCompiler {
public:
    SceneCompiler(std::string worldId,
                  std::uint64_t masterSeed,
                  const ResolvedProc2BBudget& budget,
                  CompilerAdmissionPolicy admission = {});

    [[nodiscard]] const ResolvedProc2BBudget& budget() const noexcept { return m_budget; }
    [[nodiscard]] const CompilerAdmissionPolicy& admissionPolicy() const noexcept { return m_admission; }
    [[nodiscard]] const ConstructionCost& constructionCost() const noexcept { return m_cost; }
    // Producers call this before allocating large temporary meshes. addMesh
    // repeats the check at the ownership boundary; no counter is charged twice.
    void checkMeshCapacity(std::size_t vertices, std::size_t indices) const;

    // Register an immutable prepared mip-chain payload (`TexturePayload`) with
    // verified SHA-256 content identity. Returns `scene::kNoTexture` if null
    // or if adding it would exceed `budget().maxTextureBytes`.
    [[nodiscard]] scene::TextureIndex addPreparedTexture(
        const std::string& debugUri,
        std::shared_ptr<const scene::TexturePayload> payload,
        scene::TextureSource::Role role,
        bool sRGB,
        scene::TextureSource::Wrap wrapU = scene::TextureSource::Wrap::Repeat,
        scene::TextureSource::Wrap wrapV = scene::TextureSource::Wrap::Repeat);

    // Compile a `SemanticMaterialSpec` into the appropriate 3-class execution
    // tier (`TexturedUnlit`, `CorePbr`, or `ExtendedPbr`) for `m_budget`.
    [[nodiscard]] scene::MaterialIndex addSemanticMaterial(const SemanticMaterialSpec& spec);

    // Repair/verify normals & tangents, partition static opaque meshes into
    // frustum/LRZ-friendly `MeshChunk`s, and append to `Scene::meshes`.
    [[nodiscard]] scene::MeshIndex addMesh(scene::MeshData mesh,
                                           bool partitionIntoChunks = true,
                                           bool computeMikkTangents = true);

    std::size_t addObject(const std::string& name,
                          scene::MeshIndex mesh,
                          scene::MaterialIndex material,
                          const math::mat4& transform = math::mat4(1.0f),
                          bool castShadows = true,
                          bool windSway = false);

    std::size_t addInstancedObject(const std::string& name,
                                   scene::MeshIndex mesh,
                                   scene::MaterialIndex material,
                                   std::vector<math::mat4> instanceTransforms,
                                   std::vector<math::vec4> instanceTints = {},
                                   bool castShadows = true,
                                   bool windSway = false);

    std::size_t addLivingObject(const std::string& name,
                                scene::MeshIndex mesh,
                                scene::MaterialIndex material,
                                const LivingPhaseChannel& channel,
                                const math::mat4& transform = math::mat4(1.0f),
                                std::vector<math::mat4> instanceTransforms = {});

    void addPunctualLight(const pbr::LightDescriptor& light);
    void setAtmosphere(const pbr::Atmosphere& atmosphere);

    // Finalize, compute keepout clearance against `keepout` (if provided),
    // run `mgfx::scene::validateScene`, and seal deterministic `ContentReceipt`.
    [[nodiscard]] CompiledWorld finalize(const ISpatialKeepoutField* keepout = nullptr);

private:
    static void ensureValidVertexFrames(scene::MeshData& mesh, bool tryMikk);
    void checkObjectCapacity(scene::MeshIndex mesh, scene::MaterialIndex material,
                             std::size_t instances) const;

    std::string m_worldId;
    std::uint64_t m_masterSeed = 0;
    ResolvedProc2BBudget m_budget;
    CompilerAdmissionPolicy m_admission;
    ConstructionCost m_cost;
    scene::Scene m_scene;
    std::vector<LivingObjectBinding> m_livingObjects;

    std::size_t m_accumulatedTextureBytes = 0;
    std::uint32_t m_texturedUnlitCount = 0;
    std::uint32_t m_corePbrCount = 0;
    std::uint32_t m_extendedPbrCount = 0;
};

} // namespace mgfx::procedural2B
