#pragma once

#include "mgfx/MaterialHandle.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Image.h"
#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Descriptor.h"
#include "mgfx/pbr/Material.h"
#include "mgfx/pbr/MaterialPack.h"
#include "mgfx/pbr/RenderSchema.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace mgfx {
class DigitalPanel;

// Bounded material execution family. This is intentionally NOT a free-form
// shader permutation key: CorePbr/ExtendedPbr retain general mesh semantics.
// Direct generations may admit texture-free opaque unlit material candidates;
// FrameDrawIndex also checks draw layout/deformation before using that family.
// Classification follows desired scalars/bindings and freezes with each draw snapshot.
enum class MaterialExecutionClass : std::uint8_t {
    CorePbr = 0,
    ExtendedPbr = 1,
    OpaqueUnlit = 2,
    TranslucentUnlit = 3,
    OpaqueUnlitGuide = 4,
    OpaqueUnlitTextured = 5,
    DigitalPanel = 6,
};

// Rgba8Mean: linear RGBA8 RGB = 0.5 * mean(unit tangent normal) + 0.5.
// Mean length carries unresolved variation. Alpha has no normal semantics.
enum class NormalMapEncoding { Direction, Rgba8Mean };

// Imported metallic/roughness alpha is normally unused. Local wetness or
// procedural ORME.a emissive masks must be explicitly authored on the MRAO binding.
enum class MraoAlphaMeaning { Unused, Wetness, EmissiveMask };
// Binding 18 has one explicitly selected interpretation. WorldWetness consumes
// a linear scalar field using draw.extraData={originX,originZ,1/width,1/length};
// it is mutually exclusive with UV-space parallax height.
enum class HeightMapMeaning { Parallax, WorldWetness };
// Terrain layering is an explicit, mutually exclusive use of bindings 4..12.
// Each family supplies albedo, RGBA8 mean-normal and MRAO in that order.
enum class TerrainLayerRole {
    None, SandAlbedo, SandNormalMean, SandMrao, RockAlbedo, RockNormalMean,
    RockMrao, VegetationAlbedo, VegetationNormalMean, VegetationMrao
};

// Borrowed images must belong to this library's Context, have sampled usage
// and depth one: all current material slots consume 2D views.
// The caller keeps them alive and provides their shader-read synchronization.
struct MaterialTextureInputs {
    const vk::Image* albedo               = nullptr;
    const vk::Image* normal               = nullptr;
    const vk::Image* mrao                 = nullptr;
    const vk::Image* occlusion            = nullptr;
    const vk::Image* emissive             = nullptr;
    const vk::Image* transmission         = nullptr;
    const vk::Image* specular             = nullptr;
    const vk::Image* specularColor        = nullptr;
    const vk::Image* thickness            = nullptr;
    const vk::Image* iridescence          = nullptr;
    const vk::Image* iridescenceThickness = nullptr;
    const vk::Image* sheenColor           = nullptr;
    const vk::Image* sheenRoughness       = nullptr;
    const vk::Image* clearcoat            = nullptr;
    const vk::Image* clearcoatRoughness   = nullptr;
    const vk::Image* clearcoatNormal      = nullptr;
    const vk::Image* anisotropy           = nullptr;
    const vk::Image* height               = nullptr;
    NormalMapEncoding normalEncoding = NormalMapEncoding::Direction;
    NormalMapEncoding clearcoatNormalEncoding = NormalMapEncoding::Direction;
    MraoAlphaMeaning mraoAlpha = MraoAlphaMeaning::Unused;
    HeightMapMeaning heightMeaning = HeightMapMeaning::Parallax;
    bool toksvigRoughnessBaked = false;
};

struct MaterialKey {
    pbr::PackedMaterialUBO ubo;
    bool doubleSided;
    bool alphaTestedShadow;
    // Opaque and Blend can pack identically (neither has alpha cutoff). The
    // effective family must not alias when only Opaque admits a smaller shader.
    MaterialExecutionClass executionClass;
    // Preserve alpha intent even when CorePbr serves both opaque and blend.
    // CPU admission must not infer coverage from the selected shader family.
    pbr::AlphaMode alphaMode;
    // Guide intent is not packed into the UBO. Preserve it across texture edits
    // and include it in sharing identity even when the general family is used.
    bool analyticUnlitGuides;
    const vk::Image* textures[pbr::kImplementedMaterialTextureSamplerCount];
    const DigitalPanel* digitalPanel = nullptr;

    bool operator==(const MaterialKey& o) const noexcept {
        return std::memcmp(this, &o, sizeof(MaterialKey)) == 0;
    }
};

// EDUCATIONAL: Using std::string_view for hashing memory-contiguous structures 
// is drastically faster than byte-by-byte loops. Because we explicitly zero-pad 
// the MaterialKey via memset during construction, the struct representation is 
// strictly deterministic, allowing us to safely use fast block memory operations 
// (memcmp and string_view hashing) for the descriptor cache.
struct MaterialKeyHash {
    std::size_t operator()(const MaterialKey& key) const noexcept {
        return std::hash<std::string_view>{}(std::string_view(reinterpret_cast<const char*>(&key), sizeof(key)));
    }
};

inline constexpr std::size_t kMaxDomainArrayMaterialSlices = 32;

struct alignas(16) DomainMaterialArrayUBO {
    std::array<pbr::PackedMaterialUBO, kMaxDomainArrayMaterialSlices> slices{};
};
static_assert(sizeof(DomainMaterialArrayUBO) ==
              kMaxDomainArrayMaterialSlices * sizeof(pbr::PackedMaterialUBO));

struct DomainMaterialSliceInput {
    pbr::Material material{};
    MaterialTextureInputs textures{};
    std::uint32_t albedoLayer = 0;
    std::uint32_t normalLayer = 0;
    std::uint32_t mraoLayer   = 0;
};

struct MaterialFrameBinding {
    std::unique_ptr<vk::Buffer> ubo;
    VkDescriptorSet set = VK_NULL_HANDLE;
    std::uint64_t revision = 0;
    // CPU mirror of the exact payload published to this slot's GPU UBO.
    pbr::PackedMaterialUBO publishedScalars{};
    std::array<std::shared_ptr<const vk::Image>, pbr::kImplementedMaterialTextureSamplerCount> imageOwners{};
    std::uint32_t publishedTextureFlags = 0;
    bool terrainLayersComplete = false;
    bool hasTerrainLayerBindings = false;
    bool isDomainArray = false;
    MaterialExecutionClass executionClass = MaterialExecutionClass::CorePbr;
};

struct MaterialImageBinding {
    std::uint32_t binding;
    VkDescriptorImageInfo image;
    // When supplied, the owner must belong to this library's Context, have
    // sampled usage and depth one, and match the descriptor's view/sampler.
    // Raw descriptors stay caller-attested, including their required 2D view.
    std::shared_ptr<const vk::Image> owner{};
    // Base/coat normals and typed terrain-normal roles can declare means.
    // Terrain normal roles require Rgba8Mean and an owned linear RGBA8 image.
    // Other replacements default to Direction; borrowed normal means remain
    // caller-attested, including their contents and lifetime.
    NormalMapEncoding normalEncoding = NormalMapEncoding::Direction;
    // Only the MRAO binding may declare Wetness. Replacement defaults to Unused
    // and clears any prior wetness interpretation for that binding.
    MraoAlphaMeaning mraoAlpha = MraoAlphaMeaning::Unused;
    HeightMapMeaning heightMeaning = HeightMapMeaning::Parallax;
    TerrainLayerRole terrainLayer = TerrainLayerRole::None;
};

struct MaterialEntry {
    // Borrowed aliases for the selected slot; backing belongs to frames.
    vk::Buffer*                 ubo = nullptr;
    // Facts from the selected descriptor/UBO snapshot, not desired state.
    // Keep a value copy so entry/frame storage moves cannot invalidate it.
    pbr::PackedMaterialUBO      publishedScalars{};
    std::uint32_t               publishedTextureFlags = 0;
    bool                        terrainLayersComplete = false;
    bool                        hasTerrainLayerBindings = false;
    std::vector<MaterialFrameBinding> frames;
    std::array<VkDescriptorImageInfo, pbr::kImplementedMaterialTextureSamplerCount> images{};
    std::array<std::shared_ptr<const vk::Image>, pbr::kImplementedMaterialTextureSamplerCount> imageOwners{};
    std::array<TerrainLayerRole, pbr::kImplementedMaterialTextureSamplerCount> terrainLayers{};
    std::uint64_t               revision = 1;
    bool                        frozen = false;
    VkDescriptorSet             set = VK_NULL_HANDLE;
    bool                        doubleSided = false;
    bool                        alphaTestedShadow = false;
    bool                        usesSceneRefraction = false;
    MaterialExecutionClass      executionClass = MaterialExecutionClass::CorePbr;
    pbr::AlphaMode              alphaMode = pbr::AlphaMode::Opaque;
    MaterialKey                 key;
    std::uint32_t               refCount = 0;
    bool                        cached = false;
    // Unique mutable entries never enter the value-keyed sharing cache.
    bool                        cacheable = true;
    bool                        pointerKeyComplete = true;
    // Slot reuse is separate from CPU reference release. A recording-time
    // release cannot be reclaimed until that frame attempt is settled.
    std::uint64_t               lastUseSubmission = 0;
    bool                        releasedInFrame = false;
    bool                        reusable = false;
    bool                        isDomainArray = false;
    std::unique_ptr<DomainMaterialArrayUBO> domainArrayUbo;
    std::shared_ptr<DigitalPanel> digitalPanel;
};

struct MaterialLibraryConfig {
    std::uint32_t maxMaterials = 64;
    VkDescriptorSetLayout materialSetLayout = VK_NULL_HANDLE;
    std::uint32_t framesInFlight = 1;
    // Cold capabilities, enabled only after the corresponding direct unlit
    // pipelines are prepared. Standalone/composite libraries retain Core/Extended.
    bool opaqueUnlitEnabled = false;
    bool translucentUnlitEnabled = false;
    bool analyticUnlitGuidesEnabled = false;
    bool texturedUnlitEnabled = false;
    bool digitalPanelsEnabled = false;
};

class MaterialLibrary {
public:
    MaterialLibrary(vk::Context* ctx, vk::DescriptorAllocator* descAlloc, const MaterialLibraryConfig& cfg);
    ~MaterialLibrary();

    MaterialHandle createMaterial(const pbr::Material& m,
                                  const vk::Image* albedo    = nullptr,
                                  const vk::Image* normal    = nullptr,
                                  const vk::Image* mrao      = nullptr,
                                  const vk::Image* occlusion = nullptr,
                                  const vk::Image* emissive  = nullptr);

    MaterialHandle createMaterial(const pbr::Material& m,
                                  const MaterialTextureInputs& textures);

    // Use for independently mutable owners, even if their initial values are
    // identical. Unique entries remain outside the shared cache after edits.
    MaterialHandle createUniqueMaterial(const pbr::Material& m);

    // Explicit effect admission; ordinary unlit materials never become panels.
    MaterialHandle createDigitalPanelMaterial(std::shared_ptr<DigitalPanel>, bool doubleSided = false);

    // Creates a domain-coalesced CorePbr or OpaqueUnlitTextured opaque material
    // backed by a 32-slice DomainMaterialArrayUBO and VK_IMAGE_VIEW_TYPE_2D_ARRAY
    // textures at bindings 1..3.
    MaterialHandle createDomainArrayMaterial(
        std::span<const DomainMaterialSliceInput> slices,
        bool doubleSided,
        std::shared_ptr<const vk::Image> albedoArray,
        std::shared_ptr<const vk::Image> normalArray,
        std::shared_ptr<const vk::Image> mraoArray);

    // Desired-state edits after first draw apply on the next frame attempt.
    void updateMaterial(MaterialHandle h, const pbr::Material& m);
    void updateMaterialTextures(MaterialHandle h, const MaterialTextureInputs& textures);

    // Optional owner tokens are retained by desired state and frozen frame snapshots.
    // Invalid owned images reject the whole edit before desired state changes.
    // Bindings without owners remain borrowed through graphics completion;
    // their device, usage, layout and synchronization stay caller responsibilities.
    void updateMaterialImageBindings(MaterialHandle h, std::span<const MaterialImageBinding> bindings);
    // Desired-state terrain admission. Draw admission must use the frozen
    // getForDraw().terrainLayersComplete and hasTerrainLayerBindings facts.
    [[nodiscard]] bool hasTerrainLayers(MaterialHandle h) const noexcept;

    // Keep the shader family decision derived from current material intent.
    // Core PBR still supports base color, normal, ORM/AO, emission, alpha-mask,
    // IOR, scalar specularWeight/specularColorFactor, and the ordinary
    // Cook-Torrance lobe. Only features that add extra optical lobes,
    // ray-marched UV work, or extension texture traffic require ExtendedPbr.
    [[nodiscard]] static constexpr MaterialExecutionClass classifyMaterialExecution(
        const pbr::Material& material,
        const MaterialTextureInputs& textures = {},
        bool opaqueUnlitEnabled = false,
        bool translucentUnlitEnabled = false,
        bool analyticUnlitGuidesEnabled = false,
        bool texturedUnlitEnabled = false) noexcept {
        return classifyMaterialExecutionFacts({
            .unlit = material.unlit,
            .analyticUnlitGuides = material.analyticUnlitGuides,
            .alphaMode = material.alphaMode,
            .hasAlbedo = textures.albedo != nullptr,
            .hasAuxiliaryTextures = textures.normal || textures.mrao ||
                textures.occlusion || textures.emissive || textures.transmission ||
                textures.specular || textures.specularColor || textures.thickness ||
                textures.iridescence || textures.iridescenceThickness ||
                textures.sheenColor || textures.sheenRoughness || textures.clearcoat ||
                textures.clearcoatRoughness || textures.clearcoatNormal ||
                textures.anisotropy || textures.height,
            .hasSpecularTextures = textures.specular || textures.specularColor,
            .hasParallaxHeight = textures.height && textures.heightMeaning == HeightMapMeaning::Parallax,
            .clearcoatFactor = material.clearcoatFactor,
            .sheenColorFactor = material.sheenColorFactor,
            .anisotropyStrength = material.anisotropyStrength,
            .iridescenceFactor = material.iridescenceFactor,
            .transmissionFactor = material.transmissionFactor,
            .parallaxHeightScale = material.parallaxHeightScale,
        }, opaqueUnlitEnabled, translucentUnlitEnabled,
           analyticUnlitGuidesEnabled, texturedUnlitEnabled);
    }

    void releaseMaterial(MaterialHandle h) noexcept;
    // Slot liveness only; a recycled numeric handle cannot identify its former owner.
    [[nodiscard]] bool isLive(MaterialHandle h) const noexcept {
        return h < m_materials.size() && m_materials[h].refCount != 0;
    }

    // Engine-owned graphics timeline. Low-level users must provide equivalent
    // boundaries when issuing material draws without Engine.
    void beginFrame(std::uint32_t frameIndex, std::uint64_t completedSubmission);
    void settleFrame(std::uint64_t acceptedSubmission) noexcept;
    void collectCompleted(std::uint64_t completedSubmission) noexcept;

    // GPU consumers must use getForDraw within the supplied frame boundaries.
    const MaterialEntry& get(MaterialHandle handle);
    const MaterialEntry& get(MaterialHandle handle) const {
        return m_materials.at(handle);
    }
    // First draw freezes flags, scalars and images together for this attempt.
    // CPU render consumers read publishedScalars; key.ubo remains desired state.
    const MaterialEntry& getForDraw(MaterialHandle handle);
    const MaterialEntry& getForDraw(MaterialHandle handle, std::uint32_t frameSlot);

    std::uint32_t count() const {
        return static_cast<std::uint32_t>(m_materials.size());
    }

private:
    // Two cold adapters (authored inputs and packed desired state) feed one
    // policy. Native descriptor edits need no invented image pointers here.
    struct MaterialExecutionFacts {
        bool unlit;
        bool analyticUnlitGuides;
        pbr::AlphaMode alphaMode;
        bool hasAlbedo;
        bool hasAuxiliaryTextures;
        bool hasSpecularTextures;
        bool hasParallaxHeight;
        float clearcoatFactor;
        math::vec3 sheenColorFactor;
        float anisotropyStrength;
        float iridescenceFactor;
        float transmissionFactor;
        float parallaxHeightScale;
    };

    [[nodiscard]] static constexpr MaterialExecutionClass classifyMaterialExecutionFacts(
        const MaterialExecutionFacts& material,
        bool opaqueUnlitEnabled, bool translucentUnlitEnabled,
        bool analyticUnlitGuidesEnabled, bool texturedUnlitEnabled) noexcept {
        if (material.unlit) {
            // Check all resolved inputs, including maps unused by unlit today.
            if (!material.hasAuxiliaryTextures) {
                if (material.hasAlbedo) {
                    if (texturedUnlitEnabled && !material.analyticUnlitGuides &&
                        material.alphaMode == pbr::AlphaMode::Opaque)
                        return MaterialExecutionClass::OpaqueUnlitTextured;
                } else {
                    if (material.analyticUnlitGuides && analyticUnlitGuidesEnabled &&
                        material.alphaMode == pbr::AlphaMode::Opaque)
                        return MaterialExecutionClass::OpaqueUnlitGuide;
                    if (opaqueUnlitEnabled && material.alphaMode == pbr::AlphaMode::Opaque)
                        return MaterialExecutionClass::OpaqueUnlit;
                    if (translucentUnlitEnabled && material.alphaMode == pbr::AlphaMode::Blend)
                        return MaterialExecutionClass::TranslucentUnlit;
                }
            }
            return MaterialExecutionClass::CorePbr;
        }
        const bool sheen =
            material.sheenColorFactor.x != pbr::kSheenColorIdentity.x ||
            material.sheenColorFactor.y != pbr::kSheenColorIdentity.y ||
            material.sheenColorFactor.z != pbr::kSheenColorIdentity.z;
        const bool extended = material.hasSpecularTextures || material.clearcoatFactor > 0.0f ||
            sheen || material.anisotropyStrength > 0.0f || material.iridescenceFactor > 0.0f ||
            material.transmissionFactor > 0.0f ||
            (material.parallaxHeightScale > 0.0f && material.hasParallaxHeight);
        return extended ? MaterialExecutionClass::ExtendedPbr : MaterialExecutionClass::CorePbr;
    }

    [[nodiscard]] MaterialExecutionClass classifyMaterialKey(const MaterialKey& key) const noexcept;
    MaterialHandle createMaterialImpl(const pbr::Material& m,
                                      const MaterialTextureInputs& textures,
                                      bool cacheable,
                                      std::shared_ptr<DigitalPanel> panel = {});
    void initMaterialStubs();
    [[nodiscard]] std::array<VkDescriptorImageInfo, pbr::kImplementedMaterialTextureSamplerCount>
    resolveTextureImages(const MaterialTextureInputs& textures) const;
    void publishFrame(MaterialEntry& entry, std::uint32_t frameIndex);
    void uncache(MaterialEntry& entry) noexcept;

    vk::Context* m_ctx = nullptr;
    vk::DescriptorAllocator* m_descAlloc = nullptr;
    MaterialLibraryConfig m_cfg;

    std::unique_ptr<vk::Image> m_neutralNormal;
    std::unique_ptr<vk::Image> m_whiteAlbedo;
    std::unique_ptr<vk::Image> m_whiteLinear;
    std::unique_ptr<vk::Image> m_mraoStub;
    std::unique_ptr<vk::Image> m_anisotropyNeutral;
    std::unique_ptr<vk::Image> m_whiteAlbedoArray;
    std::unique_ptr<vk::Image> m_neutralNormalArray;
    std::unique_ptr<vk::Image> m_mraoStubArray;

    std::vector<MaterialEntry> m_materials;
    std::unordered_map<MaterialKey, MaterialHandle, MaterialKeyHash> m_materialCache;
    std::vector<MaterialHandle> m_freeList;
    std::uint64_t m_completedSubmission = 0;
    bool m_frameActive = false;
    std::uint32_t m_frameIndex = 0;
    std::vector<std::uint64_t> m_slotSubmissions;
};

} // namespace mgfx
