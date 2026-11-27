#include "mgfx/MaterialLibrary.h"
#include "mgfx/DigitalPanel.h"
#include "mgfx/MeshLightingContract.h"
#include "MaterialFiniteValidation.h"
#include <algorithm>
#include <stdexcept>
#include <string>

namespace mgfx {

constexpr std::array<std::uint32_t, pbr::kImplementedMaterialTextureSamplerCount> kMaterialImageBindings{
    pbr::kAlbedoBinding, pbr::kNormalBinding, pbr::kMraoBinding, pbr::kEmissiveBinding,
    pbr::kOcclusionBinding, pbr::kTransmissionBinding, pbr::kSpecularBinding,
    pbr::kSpecularColorBinding, pbr::kThicknessBinding, pbr::kIridescenceBinding,
    pbr::kIridescenceThicknessBinding, pbr::kSheenColorBinding, pbr::kSheenRoughnessBinding,
    pbr::kClearcoatBinding, pbr::kClearcoatRoughnessBinding, pbr::kClearcoatNormalBinding,
    pbr::kAnisotropyBinding, pbr::kHeightBinding
};

constexpr std::array<std::uint8_t, 4> kWhiteRGBA = { 0xFFu, 0xFFu, 0xFFu, 0xFFu };
constexpr std::array<std::uint8_t, 4> kMraoStubRGBA = { 0xFFu, 0xFFu, 0xFFu, 0x00u };
constexpr std::array<std::uint8_t, 4> kNeutralNormalRGBA = { 0x80u, 0x80u, 0xFFu, 0xFFu };
constexpr std::array<std::uint8_t, 4> kAnisotropyNeutralRGBA = { 0xFFu, 0x80u, 0xFFu, 0xFFu };

constexpr std::uint32_t kTextureFlagNormalMap          = pbr::kMaterialTextureFlagNormal;
constexpr std::uint32_t kTextureFlagClearcoatNormalMap = pbr::kMaterialTextureFlagClearcoatNormal;
constexpr std::uint32_t kTextureFlagNormalMean          = pbr::kMaterialTextureFlagNormalMean;
constexpr std::uint32_t kTextureFlagClearcoatNormalMean = pbr::kMaterialTextureFlagClearcoatNormalMean;
constexpr std::uint32_t kTextureFlagMraoAlphaWetness    = pbr::kMaterialTextureFlagMraoAlphaWetness;

namespace {

bool hasTerrainLayerBindings(const MaterialEntry& entry) noexcept {
    return std::any_of(entry.terrainLayers.begin(), entry.terrainLayers.end(),
                       [](TerrainLayerRole role) { return role != TerrainLayerRole::None; });
}

bool terrainLayersComplete(const MaterialEntry& entry, std::uint32_t flags) noexcept {
    constexpr std::uint32_t required = pbr::kMaterialTextureFlagAlbedo |
        pbr::kMaterialTextureFlagNormal | pbr::kMaterialTextureFlagNormalMean |
        pbr::kMaterialTextureFlagMrao;
    constexpr auto allowed = required | pbr::kMaterialTextureFlagWorldWetness;
    if ((flags & required) != required || (flags & ~allowed) != 0u) return false;
    // World wetness uses binding 18, independently of terrain's 4..12 roles.
    // Require the same owned, shader-readable publication as the terrain images.
    // Parallax and MRAO-alpha wetness retain their separate, unsupported meanings.
    if ((flags & pbr::kMaterialTextureFlagWorldWetness) != 0u) {
        constexpr auto index = pbr::kHeightBinding - 1u;
        if (!entry.imageOwners[index] || !entry.images[index].imageView || !entry.images[index].sampler ||
            entry.images[index].imageLayout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) return false;
    }
    const auto& material = entry.key.ubo;
    // The first terrain recipe is an opaque lit surface. It must not silently
    // discard authored emission, optical lobes, height or water semantics.
    if (entry.key.alphaMode != pbr::AlphaMode::Opaque || entry.key.digitalPanel ||
        material.mraoUnlit.w >= 0.5f || material.transmissionVolume.x != 0.0f ||
        material.transmissionVolume.y != 0.0f ||
        material.attenuationColor.w != 0.0f || material.waterOptics.x != 0.0f ||
        material.waterOptics.z != 0.0f || material.waterOptics.w != 0.0f ||
        material.specularColorClearcoat.w != 0.0f || material.ccSheenAniso.y != 0.0f ||
        material.iridescence.x != 0.0f || material.sheenColorRoughness.x != 0.0f ||
        material.sheenColorRoughness.y != 0.0f || material.sheenColorRoughness.z != 0.0f ||
        (material.emissive.w != 0.0f && (material.emissive.x != 0.0f ||
         material.emissive.y != 0.0f || material.emissive.z != 0.0f))) return false;
    for (std::size_t i = 0; i < 12; ++i) {
        if (!entry.imageOwners[i] || !entry.images[i].imageView || !entry.images[i].sampler ||
            entry.images[i].imageLayout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) return false;
    }
    if (entry.imageOwners[1]->format() != VK_FORMAT_R8G8B8A8_UNORM ||
        entry.imageOwners[2]->format() != VK_FORMAT_R8G8B8A8_UNORM) return false;
    for (std::size_t i = 0; i < 9; ++i)
        if (entry.terrainLayers[3 + i] != static_cast<TerrainLayerRole>(i + 1) ||
            entry.imageOwners[3 + i]->format() != VK_FORMAT_R8G8B8A8_UNORM) return false;
    return true;
}

void validateMaterialImage(const vk::Image& image, const vk::Context* context) {
    // Matching native handles alone cannot establish device ownership. Check
    // allocation facts before caching a pointer or retaining a desired binding.
    if (!context || !image.belongsTo(*context))
        throw std::invalid_argument("Material image belongs to a different context");
    if (!image.hasSampledUsage())
        throw std::invalid_argument("Material image requires sampled usage");
    // Image creates a 2D view exactly when depth is one. Every material slot
    // uses sampler2D; a sampled volume is valid elsewhere, not in this ABI.
    if (image.depth() != 1U)
        throw std::invalid_argument("Material image requires a 2D view");
}

void validateMaterialTextureImages(const MaterialKey& key, const vk::Context* context) {
    // Reuse the canonical texture-key order instead of maintaining another
    // list of the eighteen texture fields. Null inputs use library-owned stubs.
    for (const auto* image : key.textures)
        if (image) validateMaterialImage(*image, context);
}

constexpr std::uint32_t bindingPresenceFlag(std::uint32_t binding) noexcept {
    switch (binding) {
        case pbr::kAlbedoBinding:               return pbr::kMaterialTextureFlagAlbedo;
        case pbr::kNormalBinding:               return kTextureFlagNormalMap;
        case pbr::kMraoBinding:                 return pbr::kMaterialTextureFlagMrao;
        case pbr::kEmissiveBinding:             return pbr::kMaterialTextureFlagEmissive;
        case pbr::kOcclusionBinding:            return pbr::kMaterialTextureFlagOcclusion;
        case pbr::kTransmissionBinding:         return pbr::kMaterialTextureFlagTransmission;
        case pbr::kSpecularBinding:             return pbr::kMaterialTextureFlagSpecular;
        case pbr::kSpecularColorBinding:        return pbr::kMaterialTextureFlagSpecularColor;
        case pbr::kThicknessBinding:            return pbr::kMaterialTextureFlagThickness;
        case pbr::kIridescenceBinding:          return pbr::kMaterialTextureFlagIridescence;
        case pbr::kIridescenceThicknessBinding: return pbr::kMaterialTextureFlagIridescenceThickness;
        case pbr::kSheenColorBinding:           return pbr::kMaterialTextureFlagSheenColor;
        case pbr::kSheenRoughnessBinding:       return pbr::kMaterialTextureFlagSheenRoughness;
        case pbr::kClearcoatBinding:            return pbr::kMaterialTextureFlagClearcoat;
        case pbr::kClearcoatRoughnessBinding:   return pbr::kMaterialTextureFlagClearcoatRoughness;
        case pbr::kClearcoatNormalBinding:      return kTextureFlagClearcoatNormalMap;
        case pbr::kAnisotropyBinding:           return pbr::kMaterialTextureFlagAnisotropy;
        case pbr::kHeightBinding:               return pbr::kMaterialTextureFlagHeight;
        default:                                return 0U;
    }
}

void validateNormalEncoding(NormalMapEncoding encoding, bool normalBinding,
                            const vk::Image* owner) {
    if (encoding != NormalMapEncoding::Direction && encoding != NormalMapEncoding::Rgba8Mean)
        throw std::invalid_argument("Unknown normal map encoding");
    if (encoding == NormalMapEncoding::Rgba8Mean) {
        if (!normalBinding)
            throw std::invalid_argument("Normal means require a normal image binding");
        if (owner && owner->format() != VK_FORMAT_R8G8B8A8_UNORM)
            throw std::invalid_argument("Normal means require linear RGBA8 image contents");
    }
}

void validateMraoAlpha(MraoAlphaMeaning meaning, bool mraoBinding) {
    if (meaning != MraoAlphaMeaning::Unused &&
        meaning != MraoAlphaMeaning::Wetness &&
        meaning != MraoAlphaMeaning::EmissiveMask)
        throw std::invalid_argument("Unknown MRAO alpha meaning");
    if ((meaning == MraoAlphaMeaning::Wetness ||
         meaning == MraoAlphaMeaning::EmissiveMask) && !mraoBinding)
        throw std::invalid_argument("MRAO alpha semantic requires a MRAO image binding");
}

float materialExtTextureFlags(const MaterialTextureInputs& textures) noexcept {
    std::uint32_t extFlags = 0u;
    if (textures.mrao && textures.mraoAlpha == MraoAlphaMeaning::EmissiveMask) {
        extFlags |= pbr::kMaterialExtFlagMraoAlphaEmissiveMask;
    }
    if (textures.mrao && textures.toksvigRoughnessBaked) {
        extFlags |= pbr::kMaterialExtFlagToksvigRoughnessBaked;
    }
    return static_cast<float>(extFlags);
}

void validateHeightMeaning(HeightMapMeaning meaning, bool heightBinding) {
    if (meaning != HeightMapMeaning::Parallax && meaning != HeightMapMeaning::WorldWetness)
        throw std::invalid_argument("Unknown height binding meaning");
    if (meaning == HeightMapMeaning::WorldWetness && !heightBinding)
        throw std::invalid_argument("World wetness requires binding 18");
}

std::uint32_t materialBindingFlags(std::uint32_t flags, std::uint32_t binding,
                                  NormalMapEncoding encoding,
                                  MraoAlphaMeaning mraoAlpha = MraoAlphaMeaning::Unused,
                                  HeightMapMeaning heightMeaning = HeightMapMeaning::Parallax) noexcept {
    const auto present = bindingPresenceFlag(binding);
    const auto mean = binding == pbr::kNormalBinding ? kTextureFlagNormalMean
        : binding == pbr::kClearcoatNormalBinding ? kTextureFlagClearcoatNormalMean : 0U;
    flags = (flags | present) & ~mean;
    if (encoding == NormalMapEncoding::Rgba8Mean) flags |= mean;
    if (binding == pbr::kMraoBinding) {
        flags &= ~kTextureFlagMraoAlphaWetness;
        if (mraoAlpha == MraoAlphaMeaning::Wetness) flags |= kTextureFlagMraoAlphaWetness;
    }
    if (binding == pbr::kHeightBinding) {
        flags &= ~pbr::kMaterialTextureFlagWorldWetness;
        if (heightMeaning == HeightMapMeaning::WorldWetness) {
            flags &= ~pbr::kMaterialTextureFlagHeight;
            flags |= pbr::kMaterialTextureFlagWorldWetness;
        }
    }
    return flags;
}

} // namespace

float materialTextureFlags(const MaterialTextureInputs& textures) {
    validateNormalEncoding(textures.normalEncoding, textures.normal != nullptr, textures.normal);
    validateNormalEncoding(textures.clearcoatNormalEncoding,
        textures.clearcoatNormal != nullptr, textures.clearcoatNormal);
    validateMraoAlpha(textures.mraoAlpha, textures.mrao != nullptr);
    validateHeightMeaning(textures.heightMeaning, textures.height != nullptr);
    std::uint32_t flags = 0;
    if (textures.albedo)
        flags = materialBindingFlags(flags, pbr::kAlbedoBinding, NormalMapEncoding::Direction);
    if (textures.normal)
        flags = materialBindingFlags(flags, pbr::kNormalBinding, textures.normalEncoding);
    if (textures.mrao)
        flags = materialBindingFlags(flags, pbr::kMraoBinding, NormalMapEncoding::Direction, textures.mraoAlpha);
    if (textures.emissive)
        flags = materialBindingFlags(flags, pbr::kEmissiveBinding, NormalMapEncoding::Direction);
    if (textures.occlusion)
        flags = materialBindingFlags(flags, pbr::kOcclusionBinding, NormalMapEncoding::Direction);
    if (textures.transmission)
        flags = materialBindingFlags(flags, pbr::kTransmissionBinding, NormalMapEncoding::Direction);
    if (textures.specular)
        flags = materialBindingFlags(flags, pbr::kSpecularBinding, NormalMapEncoding::Direction);
    if (textures.specularColor)
        flags = materialBindingFlags(flags, pbr::kSpecularColorBinding, NormalMapEncoding::Direction);
    if (textures.thickness)
        flags = materialBindingFlags(flags, pbr::kThicknessBinding, NormalMapEncoding::Direction);
    if (textures.iridescence)
        flags = materialBindingFlags(flags, pbr::kIridescenceBinding, NormalMapEncoding::Direction);
    if (textures.iridescenceThickness)
        flags = materialBindingFlags(flags, pbr::kIridescenceThicknessBinding, NormalMapEncoding::Direction);
    if (textures.sheenColor)
        flags = materialBindingFlags(flags, pbr::kSheenColorBinding, NormalMapEncoding::Direction);
    if (textures.sheenRoughness)
        flags = materialBindingFlags(flags, pbr::kSheenRoughnessBinding, NormalMapEncoding::Direction);
    if (textures.clearcoat)
        flags = materialBindingFlags(flags, pbr::kClearcoatBinding, NormalMapEncoding::Direction);
    if (textures.clearcoatRoughness)
        flags = materialBindingFlags(flags, pbr::kClearcoatRoughnessBinding, NormalMapEncoding::Direction);
    if (textures.clearcoatNormal)
        flags = materialBindingFlags(flags, pbr::kClearcoatNormalBinding, textures.clearcoatNormalEncoding);
    if (textures.anisotropy)
        flags = materialBindingFlags(flags, pbr::kAnisotropyBinding, NormalMapEncoding::Direction);
    if (textures.height)
        flags = materialBindingFlags(flags, pbr::kHeightBinding, NormalMapEncoding::Direction,
            MraoAlphaMeaning::Unused, textures.heightMeaning);
    if (textures.mrao && textures.occlusion && textures.mrao == textures.occlusion) {
        flags |= pbr::kMaterialTextureFlagOcclusionSharesMrao;
    }
    return static_cast<float>(flags);
}

void assignTextureKey(MaterialKey& key,
                      const MaterialTextureInputs& textures) noexcept {
    key.textures[0] = textures.albedo;
    key.textures[1] = textures.normal;
    key.textures[2] = textures.mrao;
    key.textures[3] = textures.emissive;
    key.textures[4] = textures.occlusion;
    key.textures[5] = textures.transmission;
    key.textures[6] = textures.specular;
    key.textures[7] = textures.specularColor;
    key.textures[8] = textures.thickness;
    key.textures[9] = textures.iridescence;
    key.textures[10] = textures.iridescenceThickness;
    key.textures[11] = textures.sheenColor;
    key.textures[12] = textures.sheenRoughness;
    key.textures[13] = textures.clearcoat;
    key.textures[14] = textures.clearcoatRoughness;
    key.textures[15] = textures.clearcoatNormal;
    key.textures[16] = textures.anisotropy;
    key.textures[17] = textures.height;
}

MaterialExecutionClass MaterialLibrary::classifyMaterialKey(const MaterialKey& key) const noexcept {
    if (key.digitalPanel) return MaterialExecutionClass::DigitalPanel;
    const auto& material = key.ubo;
    const auto flags = static_cast<std::uint32_t>(material.transmissionVolume.w);
    // Encoding/alias bits describe existing samples, not extra inputs. Both
    // height interpretations exclude texture-free unlit; only Height runs POM.
    constexpr auto auxiliaryTextures = pbr::kMaterialTextureFlagsMask &
        ~(pbr::kMaterialTextureFlagAlbedo | pbr::kMaterialTextureFlagNormalMean |
          pbr::kMaterialTextureFlagClearcoatNormalMean | pbr::kMaterialTextureFlagMraoAlphaWetness |
          pbr::kMaterialTextureFlagOcclusionSharesMrao);
    return classifyMaterialExecutionFacts({
        .unlit = material.mraoUnlit.w >= 0.5f,
        .analyticUnlitGuides = key.analyticUnlitGuides,
        .alphaMode = key.alphaMode,
        .hasAlbedo = (flags & pbr::kMaterialTextureFlagAlbedo) != 0u,
        .hasAuxiliaryTextures = (flags & auxiliaryTextures) != 0u,
        .hasSpecularTextures = (flags & (pbr::kMaterialTextureFlagSpecular |
            pbr::kMaterialTextureFlagSpecularColor)) != 0u,
        .hasParallaxHeight = (flags & pbr::kMaterialTextureFlagHeight) != 0u,
        .clearcoatFactor = material.specularColorClearcoat.w,
        .sheenColorFactor = math::vec3(material.sheenColorRoughness),
        .anisotropyStrength = material.ccSheenAniso.y,
        .iridescenceFactor = material.iridescence.x,
        .transmissionFactor = material.transmissionVolume.x,
        .parallaxHeightScale = material.attenuationColor.w,
    }, m_cfg.opaqueUnlitEnabled, m_cfg.translucentUnlitEnabled,
       m_cfg.analyticUnlitGuidesEnabled, m_cfg.texturedUnlitEnabled);
}

void MaterialLibrary::initMaterialStubs() {
    m_neutralNormal = std::make_unique<vk::Image>(*m_ctx, vk::Image::CreateInfo{
        .width = 1, .height = 1,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
    });
    m_neutralNormal->uploadStaged(kNeutralNormalRGBA.data(), kNeutralNormalRGBA.size());

    m_whiteLinear = std::make_unique<vk::Image>(*m_ctx, vk::Image::CreateInfo{
        .width = 1, .height = 1,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
    });
    m_whiteLinear->uploadStaged(kWhiteRGBA.data(), kWhiteRGBA.size());

    // MRAO stub: R=1 (occlusion), G=1 (roughness), B=1 (metallic), A=0 (unauthored wetness)
    m_mraoStub = std::make_unique<vk::Image>(*m_ctx, vk::Image::CreateInfo{
        .width = 1, .height = 1,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
    });
    m_mraoStub->uploadStaged(kMraoStubRGBA.data(), kMraoStubRGBA.size());

    // Alias whiteAlbedo to whiteLinear for now since they are structurally identical
    m_whiteAlbedo = std::make_unique<vk::Image>(*m_ctx, vk::Image::CreateInfo{
        .width = 1, .height = 1,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
    });
    m_whiteAlbedo->uploadStaged(kWhiteRGBA.data(), kWhiteRGBA.size());

    m_anisotropyNeutral = std::make_unique<vk::Image>(*m_ctx, vk::Image::CreateInfo{
        .width = 1, .height = 1,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
    });
    m_anisotropyNeutral->uploadStaged(kAnisotropyNeutralRGBA.data(), kAnisotropyNeutralRGBA.size());

    m_whiteAlbedoArray = std::make_unique<vk::Image>(*m_ctx, vk::Image::CreateInfo{
        .width = 1, .height = 1, .arrayLayers = 1, .force2DArrayView = true,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
    });
    m_whiteAlbedoArray->uploadStaged(kWhiteRGBA.data(), kWhiteRGBA.size());

    m_neutralNormalArray = std::make_unique<vk::Image>(*m_ctx, vk::Image::CreateInfo{
        .width = 1, .height = 1, .arrayLayers = 1, .force2DArrayView = true,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
    });
    m_neutralNormalArray->uploadStaged(kNeutralNormalRGBA.data(), kNeutralNormalRGBA.size());

    m_mraoStubArray = std::make_unique<vk::Image>(*m_ctx, vk::Image::CreateInfo{
        .width = 1, .height = 1, .arrayLayers = 1, .force2DArrayView = true,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
    });
    m_mraoStubArray->uploadStaged(kMraoStubRGBA.data(), kMraoStubRGBA.size());
}

MaterialLibrary::MaterialLibrary(vk::Context* ctx, vk::DescriptorAllocator* descAlloc, const MaterialLibraryConfig& cfg)
    : m_ctx(ctx), m_descAlloc(descAlloc), m_cfg(cfg) {
    if (cfg.maxMaterials == 0) throw std::invalid_argument("MaterialLibrary requires material capacity");
    if (cfg.framesInFlight == 0 || cfg.framesInFlight > 64)
        throw std::invalid_argument("MaterialLibrary frame capacity must be 1..64");
    m_slotSubmissions.resize(cfg.framesInFlight, 0);
    m_materials.reserve(cfg.maxMaterials);
    m_freeList.reserve(cfg.maxMaterials); // Release/settlement must not allocate.
    m_materialCache.reserve(cfg.maxMaterials);
    initMaterialStubs();
}

MaterialHandle MaterialLibrary::createMaterial(const pbr::Material& m,
                                        const vk::Image* albedo,
                                        const vk::Image* normal,
                                        const vk::Image* mrao,
                                        const vk::Image* occlusion,
                                        const vk::Image* emissive) {
    MaterialTextureInputs textures{};
    textures.albedo    = albedo;
    textures.normal    = normal;
    textures.mrao      = mrao;
    textures.occlusion = occlusion;
    textures.emissive  = emissive;
    return createMaterial(m, textures);
}

MaterialHandle MaterialLibrary::createMaterial(const pbr::Material& m,
                                        const MaterialTextureInputs& textures) {
    return createMaterialImpl(m, textures, true);
}

MaterialHandle MaterialLibrary::createUniqueMaterial(const pbr::Material& m) {
    return createMaterialImpl(m, MaterialTextureInputs{}, false);
}

MaterialHandle MaterialLibrary::createDigitalPanelMaterial(std::shared_ptr<DigitalPanel> panel, bool doubleSided) {
    if (!m_cfg.digitalPanelsEnabled || !panel || !panel->belongsTo(m_ctx))
        throw std::invalid_argument("digital panel requires enabled same-device opaque unlit material");
    pbr::Material m;
    m.unlit = true;
    m.doubleSided = doubleSided;
    return createMaterialImpl(m, {}, true, std::move(panel));
}

MaterialHandle MaterialLibrary::createDomainArrayMaterial(
    std::span<const DomainMaterialSliceInput> slices,
    bool doubleSided,
    std::shared_ptr<const vk::Image> albedoArray,
    std::shared_ptr<const vk::Image> normalArray,
    std::shared_ptr<const vk::Image> mraoArray) {
    if (slices.empty() || slices.size() > kMaxDomainArrayMaterialSlices) {
        throw std::invalid_argument("MaterialLibrary::createDomainArrayMaterial: slice count must be 1..32");
    }
    if (albedoArray) validateMaterialImage(*albedoArray, m_ctx);
    if (normalArray) validateMaterialImage(*normalArray, m_ctx);
    if (mraoArray)   validateMaterialImage(*mraoArray, m_ctx);

    const bool unlitDomain = slices[0].material.unlit;
    const MaterialExecutionClass expectedClass = unlitDomain
        ? MaterialExecutionClass::OpaqueUnlitTextured
        : MaterialExecutionClass::CorePbr;
    if (unlitDomain && (!m_cfg.texturedUnlitEnabled || !albedoArray)) {
        throw std::invalid_argument(
            "MaterialLibrary::createDomainArrayMaterial: unlit domain array requires texturedUnlitEnabled and albedoArray");
    }

    auto arrayUbo = std::make_unique<DomainMaterialArrayUBO>();
    for (std::size_t i = 0; i < slices.size(); ++i) {
        const auto& s = slices[i];
        if (s.material.alphaMode != pbr::AlphaMode::Opaque ||
            s.material.unlit != unlitDomain ||
            s.material.analyticUnlitGuides || s.material.doubleSided != doubleSided) {
            throw std::invalid_argument("MaterialLibrary::createDomainArrayMaterial: slice requires uniform-sidedness/lighting opaque material");
        }
        auto packed = pbr::pack(s.material);
        if (const char* field = detail::nonFiniteMaterialField(packed)) {
            throw std::invalid_argument(std::string("MaterialLibrary::createDomainArrayMaterial: non-finite ") + field);
        }
        packed.transmissionVolume.w = pbr::mergeMaterialTextureFlags(
            packed.transmissionVolume.w, materialTextureFlags(s.textures));
        packed.waterOptics.w = pbr::mergeMaterialExtTextureFlags(
            packed.waterOptics.w, materialExtTextureFlags(s.textures));
        packed.waterScatter = math::vec4(
            static_cast<float>(s.albedoLayer),
            static_cast<float>(unlitDomain ? 0u : s.normalLayer),
            static_cast<float>(unlitDomain ? 0u : s.mraoLayer),
            0.0f);
        const auto actualClass = classifyMaterialExecution(
            s.material, s.textures,
            m_cfg.opaqueUnlitEnabled, m_cfg.translucentUnlitEnabled,
            m_cfg.analyticUnlitGuidesEnabled, m_cfg.texturedUnlitEnabled);
        if (actualClass != expectedClass) {
            throw std::invalid_argument(unlitDomain
                ? "MaterialLibrary::createDomainArrayMaterial: unlit slice requires OpaqueUnlitTextured execution class"
                : "MaterialLibrary::createDomainArrayMaterial: slice requires CorePbr execution class");
        }
        arrayUbo->slices[i] = packed;
    }
    for (std::size_t i = slices.size(); i < kMaxDomainArrayMaterialSlices; ++i) {
        arrayUbo->slices[i] = arrayUbo->slices[0];
    }

    auto images = resolveTextureImages(MaterialTextureInputs{});
    images[0] = (albedoArray ? albedoArray.get() : m_whiteAlbedoArray.get())->descriptorInfo();
    images[1] = (normalArray ? normalArray.get() : m_neutralNormalArray.get())->descriptorInfo();
    images[2] = (mraoArray ? mraoArray.get() : m_mraoStubArray.get())->descriptorInfo();

    MaterialKey key{};
    std::memset(&key, 0, sizeof(key));
    key.ubo = arrayUbo->slices[0];
    key.doubleSided = doubleSided;
    key.alphaTestedShadow = false;
    key.alphaMode = pbr::AlphaMode::Opaque;
    key.executionClass = expectedClass;

    collectCompleted(m_completedSubmission);
    MaterialHandle handle = kInvalidMaterial;
    if (!m_freeList.empty()) {
        handle = m_freeList.back();
        m_freeList.pop_back();
    } else {
        if (m_materials.size() >= m_cfg.maxMaterials) {
            throw std::runtime_error("MaterialLibrary::createDomainArrayMaterial: exceeded maxMaterials");
        }
        handle = static_cast<MaterialHandle>(m_materials.size());
        m_materials.push_back(MaterialEntry{});
    }

    auto& e = m_materials[handle];
    e.reusable = false;
    e.releasedInFrame = false;
    e.lastUseSubmission = 0;
    e.key = key;
    e.refCount = 1;
    e.cached = false;
    e.cacheable = false;
    e.pointerKeyComplete = false;
    e.isDomainArray = true;
    e.domainArrayUbo = std::move(arrayUbo);

    try {
        e.doubleSided = doubleSided;
        e.alphaTestedShadow = false;
        e.executionClass = expectedClass;
        e.alphaMode = pbr::AlphaMode::Opaque;
        e.digitalPanel.reset();
        e.usesSceneRefraction = false;
        e.frames.resize(m_cfg.framesInFlight);
        e.imageOwners = {};
        e.imageOwners[0] = std::move(albedoArray);
        e.imageOwners[1] = std::move(normalArray);
        e.imageOwners[2] = std::move(mraoArray);
        e.terrainLayers = {};
        e.images = images;
        e.revision = 1;
        e.frozen = false;
        for (auto& frame : e.frames) frame.revision = 0;
        for (std::uint32_t slot = 0; slot < m_cfg.framesInFlight; ++slot)
            publishFrame(e, slot);
        e.ubo = e.frames[m_frameIndex].ubo.get();
        e.set = e.frames[m_frameIndex].set;
        e.publishedScalars = e.frames[m_frameIndex].publishedScalars;
        e.publishedTextureFlags = e.frames[m_frameIndex].publishedTextureFlags;
        e.terrainLayersComplete = e.frames[m_frameIndex].terrainLayersComplete;
        e.hasTerrainLayerBindings = e.frames[m_frameIndex].hasTerrainLayerBindings;
        e.executionClass = e.frames[m_frameIndex].executionClass;
        return handle;
    } catch (...) {
        releaseMaterial(handle);
        throw;
    }
}

MaterialHandle MaterialLibrary::createMaterialImpl(const pbr::Material& m,
                                        const MaterialTextureInputs& textures,
                                        bool cacheable,
                                        std::shared_ptr<DigitalPanel> panel) {
    // Fail before classification, cache lookup, slot acquisition or GPU
    // writes. pack() replaces an unused alpha cutoff with its finite sentinel.
    const auto packed = pbr::pack(m);
    if (const char* field = detail::nonFiniteMaterialField(packed)) {
        throw std::invalid_argument(std::string("MaterialLibrary::createMaterial: non-finite ") + field);
    }
    MaterialKey key{};
    std::memset(&key, 0, sizeof(key)); // Make padding deterministic for key hashing.
    key.ubo = packed;
    key.ubo.transmissionVolume.w = pbr::mergeMaterialTextureFlags(
        key.ubo.transmissionVolume.w, materialTextureFlags(textures));
    key.ubo.waterOptics.w = pbr::mergeMaterialExtTextureFlags(
        key.ubo.waterOptics.w, materialExtTextureFlags(textures));
    key.doubleSided = m.doubleSided;
    key.alphaTestedShadow = (m.alphaMode == pbr::AlphaMode::Mask);
    key.alphaMode = m.alphaMode;
    key.analyticUnlitGuides = m.analyticUnlitGuides;
    key.digitalPanel = panel.get();
    key.executionClass = classifyMaterialKey(key);
    assignTextureKey(key, textures);
    validateMaterialTextureImages(key, m_ctx);

    if (m.analyticUnlitGuides) {
        const bool hasTextureIds = m.baseColorTex || m.metallicRoughnessTex || m.normalTex ||
            m.occlusionTex || m.emissiveTex || m.specularTex || m.specularColorTex ||
            m.clearcoatTex || m.clearcoatRoughnessTex || m.clearcoatNormalTex ||
            m.sheenColorTex || m.sheenRoughnessTex || m.transmissionTex || m.thicknessTex ||
            m.iridescenceTex || m.iridescenceThicknessTex || m.anisotropyTex || m.heightTex;
        if (key.executionClass != MaterialExecutionClass::OpaqueUnlitGuide || hasTextureIds ||
            m.emissiveStrength != 1.0f) {
            throw std::invalid_argument("analytic unlit guides require enabled, texture-free opaque unlit materials and unit guide strength");
        }
    }

    // Deduplication is valid even when the slab has reached maxMaterials.
    // Capacity limits apply only when a genuinely new live slot is required.
    if (cacheable) {
        if (auto it = m_materialCache.find(key); it != m_materialCache.end()) {
            m_materials[it->second].refCount++;
            return it->second;
        }
    }

    const auto images = resolveTextureImages(textures);
    collectCompleted(m_completedSubmission);
    MaterialHandle handle = kInvalidMaterial;
    if (!m_freeList.empty()) {
        handle = m_freeList.back();
        m_freeList.pop_back();
    } else {
        if (m_materials.size() >= m_cfg.maxMaterials) {
            throw std::runtime_error("MaterialLibrary::createMaterial: exceeded maxMaterials");
        }
        handle = static_cast<MaterialHandle>(m_materials.size());
        m_materials.push_back(MaterialEntry{});
    }

    auto& e = m_materials[handle];
    e.reusable = false;
    e.releasedInFrame = false;
    e.lastUseSubmission = 0;
    e.key = key;
    e.refCount = 1;
    e.cached = false;
    e.cacheable = cacheable;
    e.pointerKeyComplete = true;
    e.isDomainArray = false;
    e.domainArrayUbo.reset();

    try {
        e.doubleSided = key.doubleSided;
        e.alphaTestedShadow = key.alphaTestedShadow;
        e.executionClass = key.executionClass;
        e.alphaMode = m.alphaMode;
        e.digitalPanel = std::move(panel);
        e.usesSceneRefraction = key.ubo.mraoUnlit.w < 0.5f
            && key.ubo.normalAlphaIor.z > MGFX_WATER_REFRACTION_IOR_EXCLUSIVE_MIN
            && key.ubo.transmissionVolume.x > 0.0f;
        e.frames.resize(m_cfg.framesInFlight);
        e.imageOwners = {};
        e.terrainLayers = {};
        e.images = images;
        e.revision = 1;
        e.frozen = false;
        for (auto& frame : e.frames) frame.revision = 0;
        // Creation/reuse is completion-qualified, so every backing is safe here.
        for (std::uint32_t slot = 0; slot < m_cfg.framesInFlight; ++slot)
            publishFrame(e, slot);
        e.ubo = e.frames[m_frameIndex].ubo.get();
        e.set = e.frames[m_frameIndex].set;
        e.publishedScalars = e.frames[m_frameIndex].publishedScalars;
        e.publishedTextureFlags = e.frames[m_frameIndex].publishedTextureFlags;
        e.terrainLayersComplete = e.frames[m_frameIndex].terrainLayersComplete;
        e.hasTerrainLayerBindings = e.frames[m_frameIndex].hasTerrainLayerBindings;
        e.executionClass = e.frames[m_frameIndex].executionClass;

        if (e.cacheable) e.cached = m_materialCache.insert({key, handle}).second;

        return handle;
    } catch (...) {
        // No material handle escaped. Keep allocated backing storage reusable
        // and roll back the unpublished reference after allocation/cache failure.
        releaseMaterial(handle);
        throw;
    }
}

void MaterialLibrary::releaseMaterial(MaterialHandle h) noexcept {
    if (h >= m_materials.size() || m_materials[h].refCount == 0) return;
    auto& entry = m_materials[h];
    if (--entry.refCount != 0) return;
    if (entry.cached) {
        m_materialCache.erase(entry.key);
        entry.cached = false;
    }
    entry.releasedInFrame = m_frameActive;
    // The slot stays resident until the last accepted graphics use completes.
    // No allocation or descriptor/UBO mutation occurs on CPU reference release.
    if (!entry.releasedInFrame && entry.lastUseSubmission <= m_completedSubmission) {
        entry.reusable = true;
        entry.imageOwners = {};
        entry.digitalPanel.reset();
        entry.domainArrayUbo.reset();
        entry.isDomainArray = false;
        entry.terrainLayersComplete = false;
        entry.hasTerrainLayerBindings = false;
        for (auto& frame : entry.frames) {
            frame.imageOwners = {};
            frame.terrainLayersComplete = false;
            frame.hasTerrainLayerBindings = false;
            frame.isDomainArray = false;
        }
        m_freeList.push_back(h);
    }
}

void MaterialLibrary::collectCompleted(std::uint64_t completedSubmission) noexcept {
    m_completedSubmission = std::max(m_completedSubmission, completedSubmission);
    for (MaterialHandle h = 0; h < m_materials.size(); ++h) {
        auto& entry = m_materials[h];
        if (entry.refCount == 0 && !entry.reusable && !entry.releasedInFrame &&
            entry.lastUseSubmission <= m_completedSubmission) {
            entry.reusable = true;
            entry.imageOwners = {};
            entry.digitalPanel.reset();
            entry.domainArrayUbo.reset();
            entry.isDomainArray = false;
            entry.terrainLayersComplete = false;
            entry.hasTerrainLayerBindings = false;
            for (auto& frame : entry.frames) {
                frame.imageOwners = {};
                frame.terrainLayersComplete = false;
                frame.hasTerrainLayerBindings = false;
                frame.isDomainArray = false;
            }
            m_freeList.push_back(h);
        }
    }
}

void MaterialLibrary::beginFrame(std::uint32_t frameIndex, std::uint64_t completedSubmission) {
    if (m_frameActive) throw std::logic_error("MaterialLibrary frame already active");
    if (frameIndex >= m_cfg.framesInFlight)
        throw std::out_of_range("MaterialLibrary frame slot");
    collectCompleted(completedSubmission);
    if (m_slotSubmissions[frameIndex] > m_completedSubmission)
        throw std::logic_error("MaterialLibrary frame slot is still in flight");
    m_frameIndex = frameIndex;
    for (auto& e : m_materials) {
        e.frozen = false;
        if (!e.frames.empty()) {
            e.ubo = e.frames[frameIndex].ubo.get();
            e.set = e.frames[frameIndex].set;
            e.publishedScalars = e.frames[frameIndex].publishedScalars;
            e.publishedTextureFlags = e.frames[frameIndex].publishedTextureFlags;
            e.terrainLayersComplete = e.frames[frameIndex].terrainLayersComplete;
            e.hasTerrainLayerBindings = e.frames[frameIndex].hasTerrainLayerBindings;
            e.isDomainArray = e.frames[frameIndex].isDomainArray;
            e.executionClass = e.frames[frameIndex].executionClass;
        }
    }
    m_frameActive = true;
}

void MaterialLibrary::settleFrame(std::uint64_t acceptedSubmission) noexcept {
    if (!m_frameActive) return;
    if (acceptedSubmission != 0) m_slotSubmissions[m_frameIndex] = acceptedSubmission;
    for (auto& entry : m_materials) {
        // Conservatively protect all live slots, including references released
        // during this attempt. Rejection does not advance their GPU-use serial.
        if (acceptedSubmission != 0 && (entry.refCount != 0 || entry.releasedInFrame))
            entry.lastUseSubmission = std::max(entry.lastUseSubmission, acceptedSubmission);
        entry.releasedInFrame = false;
    }
    m_frameActive = false;
    collectCompleted(m_completedSubmission);
}

void MaterialLibrary::uncache(MaterialEntry& e) noexcept {
    if (e.cached) { m_materialCache.erase(e.key); e.cached = false; }
}

void MaterialLibrary::updateMaterial(MaterialHandle h, const pbr::Material& m) {
    if (h >= m_materials.size() || m_materials[h].refCount == 0) return;
    const auto packed = pbr::pack(m);
    if (const char* field = detail::nonFiniteMaterialField(packed)) {
        throw std::invalid_argument(std::string("MaterialLibrary::updateMaterial: non-finite ") + field);
    }
    auto& e = m_materials[h];
    auto key = e.key;
    key.ubo = packed;
    key.ubo.transmissionVolume.w = pbr::mergeMaterialTextureFlags(
        key.ubo.transmissionVolume.w, e.key.ubo.transmissionVolume.w);
    key.ubo.waterOptics.w = pbr::mergeMaterialExtTextureFlags(
        key.ubo.waterOptics.w, e.key.ubo.waterOptics.w);
    key.doubleSided = m.doubleSided;
    key.alphaTestedShadow = (m.alphaMode == pbr::AlphaMode::Mask);
    key.alphaMode = m.alphaMode;
    key.analyticUnlitGuides = m.analyticUnlitGuides;
    key.executionClass = classifyMaterialKey(key);
    if (key == e.key) return;
    uncache(e);
    e.key = key;
    ++e.revision;
    // Mutations change desired state only. The first draw publishes a snapshot.
    if (e.cacheable && e.pointerKeyComplete) e.cached = m_materialCache.insert({e.key, h}).second;
}

void MaterialLibrary::updateMaterialTextures(MaterialHandle h, const MaterialTextureInputs& textures) {
    if (h >= m_materials.size() || m_materials[h].refCount == 0) return;
    auto& e = m_materials[h];
    auto key = e.key;
    assignTextureKey(key, textures);
    validateMaterialTextureImages(key, m_ctx);
    key.ubo.transmissionVolume.w = pbr::mergeMaterialTextureFlags(
        key.ubo.transmissionVolume.w, materialTextureFlags(textures));
    key.ubo.waterOptics.w = pbr::mergeMaterialExtTextureFlags(
        key.ubo.waterOptics.w, materialExtTextureFlags(textures));
    key.executionClass = classifyMaterialKey(key);
    const auto images = resolveTextureImages(textures);
    const bool sameImages = std::equal(images.begin(), images.end(), e.images.begin(),
        [](const auto& a, const auto& b) {
            return a.sampler == b.sampler && a.imageView == b.imageView && a.imageLayout == b.imageLayout;
        });
    const bool hasOwners = std::any_of(e.imageOwners.begin(), e.imageOwners.end(),
        [](const auto& owner) { return static_cast<bool>(owner); });
    const bool hasLayers = std::any_of(e.terrainLayers.begin(), e.terrainLayers.end(),
        [](TerrainLayerRole role) { return role != TerrainLayerRole::None; });
    if (e.pointerKeyComplete && key == e.key && sameImages && !hasOwners && !hasLayers) return;
    uncache(e);
    e.pointerKeyComplete = true;
    e.imageOwners = {}; // Complete pointer-only replacement restores borrowed bindings.
    e.terrainLayers = {};
    e.images = images;
    e.key = key;
    ++e.revision;
    if (e.cacheable) e.cached = m_materialCache.insert({e.key, h}).second;
}

void MaterialLibrary::updateMaterialImageBindings(
    MaterialHandle h, std::span<const MaterialImageBinding> bindings) {
    if (h >= m_materials.size() || m_materials[h].refCount == 0 || bindings.empty()) return;
    // Validate the whole edit before changing desired state.
    for (const auto& binding : bindings) {
        if (std::find(kMaterialImageBindings.begin(), kMaterialImageBindings.end(), binding.binding)
                == kMaterialImageBindings.end() || !binding.image.imageView || !binding.image.sampler)
            throw std::invalid_argument("Invalid material image binding");
        const auto layer = static_cast<unsigned>(binding.terrainLayer);
        if (layer > 9 || (layer && (binding.binding != pbr::kEmissiveBinding + layer - 1u ||
            !binding.owner || binding.owner->format() != VK_FORMAT_R8G8B8A8_UNORM)))
            throw std::invalid_argument("Terrain layer role requires its designated owned RGBA8 binding");
        const bool terrainNormal = layer != 0u && (layer - 1u) % 3u == 1u;
        if (terrainNormal && binding.normalEncoding != NormalMapEncoding::Rgba8Mean)
            throw std::invalid_argument("Terrain layer normals require mean-normal encoding");
        validateNormalEncoding(binding.normalEncoding,
            binding.binding == pbr::kNormalBinding || binding.binding == pbr::kClearcoatNormalBinding || terrainNormal,
            binding.owner.get());
        validateMraoAlpha(binding.mraoAlpha, binding.binding == pbr::kMraoBinding);
        validateHeightMeaning(binding.heightMeaning, binding.binding == pbr::kHeightBinding);
        if (binding.owner) {
            validateMaterialImage(*binding.owner, m_ctx);
            const auto info = binding.owner->descriptorInfo();
            if (info.imageView != binding.image.imageView || info.sampler != binding.image.sampler)
                throw std::invalid_argument("Material image owner does not match its descriptor");
        }
    }
    auto& e = m_materials[h];
    bool changed = e.pointerKeyComplete;
    auto flags = static_cast<std::uint32_t>(e.key.ubo.transmissionVolume.w);
    auto extFlags = static_cast<std::uint32_t>(
        e.key.ubo.waterOptics.w >= 0.0f ? e.key.ubo.waterOptics.w + 0.5f : 0.0f);
    auto images = e.images;
    for (const auto& binding : bindings) {
        const auto index = std::find(kMaterialImageBindings.begin(), kMaterialImageBindings.end(), binding.binding)
            - kMaterialImageBindings.begin();
        const auto& prior = e.images[index];
        changed |= prior.imageView != binding.image.imageView || prior.sampler != binding.image.sampler
            || prior.imageLayout != binding.image.imageLayout
            || e.imageOwners[index].get() != binding.owner.get() || e.terrainLayers[index] != binding.terrainLayer;
        if (binding.terrainLayer != TerrainLayerRole::None) {
            flags &= ~bindingPresenceFlag(binding.binding);
            if (binding.binding == pbr::kMraoBinding) {
                extFlags &= ~pbr::kMaterialExtFlagMraoAlphaEmissiveMask;
            }
        } else {
            flags = materialBindingFlags(flags, binding.binding, binding.normalEncoding, binding.mraoAlpha, binding.heightMeaning);
            if (binding.binding == pbr::kMraoBinding) {
                extFlags &= ~pbr::kMaterialExtFlagMraoAlphaEmissiveMask;
                if (binding.mraoAlpha == MraoAlphaMeaning::EmissiveMask) {
                    extFlags |= pbr::kMaterialExtFlagMraoAlphaEmissiveMask;
                }
            }
        }
        images[index] = binding.image;
    }
    // Native edits can replace either member of an existing alias, including
    // both in one batch. Derive the relationship from the final descriptors.
    flags &= ~pbr::kMaterialTextureFlagOcclusionSharesMrao;
    const auto& mrao = images[2];
    const auto& occlusion = images[4];
    if ((flags & (pbr::kMaterialTextureFlagMrao | pbr::kMaterialTextureFlagOcclusion)) ==
            (pbr::kMaterialTextureFlagMrao | pbr::kMaterialTextureFlagOcclusion) &&
        mrao.imageView == occlusion.imageView && mrao.sampler == occlusion.sampler &&
        mrao.imageLayout == occlusion.imageLayout) {
        flags |= pbr::kMaterialTextureFlagOcclusionSharesMrao;
    }
    auto key = e.key;
    key.ubo.transmissionVolume.w = static_cast<float>(flags);
    key.ubo.waterOptics.w = static_cast<float>(extFlags);
    key.executionClass = classifyMaterialKey(key);
    changed |= key != e.key;
    if (!changed) return;
    uncache(e); // Native overrides cannot participate in the pointer-keyed cache.
    e.pointerKeyComplete = false;
    for (const auto& binding : bindings) {
        const auto index = std::find(kMaterialImageBindings.begin(), kMaterialImageBindings.end(), binding.binding)
            - kMaterialImageBindings.begin();
        e.images[index] = binding.image;
        e.imageOwners[index] = binding.owner;
        e.terrainLayers[index] = binding.terrainLayer;
    }
    e.key = key;
    ++e.revision;
}

bool MaterialLibrary::hasTerrainLayers(MaterialHandle h) const noexcept {
    if (h >= m_materials.size() || m_materials[h].refCount == 0) return false;
    const auto& e = m_materials[h];
    const auto flags = static_cast<std::uint32_t>(e.key.ubo.transmissionVolume.w);
    return terrainLayersComplete(e, flags);
}

std::array<VkDescriptorImageInfo, pbr::kImplementedMaterialTextureSamplerCount>
MaterialLibrary::resolveTextureImages(const MaterialTextureInputs& textures) const {
    // These arrays follow the single binding table above: index is schema order.
    const std::array<const vk::Image*, pbr::kImplementedMaterialTextureSamplerCount> inputs{
        textures.albedo, textures.normal, textures.mrao, textures.emissive,
        textures.occlusion, textures.transmission, textures.specular, textures.specularColor,
        textures.thickness, textures.iridescence, textures.iridescenceThickness,
        textures.sheenColor, textures.sheenRoughness, textures.clearcoat,
        textures.clearcoatRoughness, textures.clearcoatNormal, textures.anisotropy, textures.height
    };
    const std::array<const vk::Image*, pbr::kImplementedMaterialTextureSamplerCount> stubs{
        m_whiteAlbedo.get(), m_neutralNormal.get(), m_mraoStub.get(), m_whiteAlbedo.get(),
        m_whiteLinear.get(), m_whiteLinear.get(), m_whiteLinear.get(), m_whiteLinear.get(),
        m_whiteLinear.get(), m_whiteLinear.get(), m_whiteLinear.get(), m_whiteAlbedo.get(),
        m_whiteLinear.get(), m_whiteLinear.get(), m_whiteLinear.get(), m_neutralNormal.get(),
        m_anisotropyNeutral.get(), m_whiteLinear.get()
    };
    std::array<VkDescriptorImageInfo, pbr::kImplementedMaterialTextureSamplerCount> images{};
    for (std::size_t i = 0; i < inputs.size(); ++i)
        images[i] = (inputs[i] ? inputs[i] : stubs[i])->descriptorInfo();
    return images;
}

void MaterialLibrary::publishFrame(MaterialEntry& e, std::uint32_t frameIndex) {
    auto& frame = e.frames[frameIndex];
    if (frame.revision == e.revision) return;
    const VkDeviceSize uboBytes = e.isDomainArray
        ? sizeof(DomainMaterialArrayUBO)
        : sizeof(pbr::PackedMaterialUBO);
    if (!frame.ubo || frame.ubo->size() != uboBytes)
        frame.ubo = std::make_unique<vk::Buffer>(*m_ctx, uboBytes,
            VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, vk::BufferLocation::HostVisible);
    if (!frame.set) frame.set = m_descAlloc->allocate(m_cfg.materialSetLayout);
    if (e.isDomainArray && e.domainArrayUbo) {
        frame.ubo->write(e.domainArrayUbo.get(), sizeof(DomainMaterialArrayUBO));
    } else {
        frame.ubo->write(&e.key.ubo, sizeof(e.key.ubo));
    }
    VkDescriptorBufferInfo buffer{};
    buffer.buffer = frame.ubo->handle();
    buffer.range = uboBytes;
    std::array<VkWriteDescriptorSet, 1 + pbr::kImplementedMaterialTextureSamplerCount> writes{};
    for (auto& write : writes) {
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet = frame.set;
        write.descriptorCount = 1;
    }
    writes[0].dstBinding = pbr::kMaterialScalarsBinding;
    writes[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    writes[0].pBufferInfo = &buffer;
    for (std::size_t i = 0; i < e.images.size(); ++i) {
        writes[i + 1].dstBinding = kMaterialImageBindings[i];
        writes[i + 1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[i + 1].pImageInfo = &e.images[i];
    }
    vkUpdateDescriptorSets(m_ctx->device().logical(), static_cast<std::uint32_t>(writes.size()),
        writes.data(), 0, nullptr);
    // Publish CPU consumers only after the matching GPU payload/descriptors.
    frame.publishedScalars = e.key.ubo;
    frame.imageOwners = e.imageOwners;
    frame.publishedTextureFlags = static_cast<std::uint32_t>(frame.publishedScalars.transmissionVolume.w);
    frame.terrainLayersComplete = terrainLayersComplete(e, frame.publishedTextureFlags);
    frame.hasTerrainLayerBindings = hasTerrainLayerBindings(e);
    frame.isDomainArray = e.isDomainArray;
    frame.executionClass = frame.hasTerrainLayerBindings
        ? MaterialExecutionClass::ExtendedPbr : e.key.executionClass;
    frame.revision = e.revision;
}

const MaterialEntry& MaterialLibrary::get(MaterialHandle handle) {
    auto& e = m_materials.at(handle);
    if (m_frameActive && !e.frozen) {
        publishFrame(e, m_frameIndex);
        e.ubo = e.frames[m_frameIndex].ubo.get();
        e.set = e.frames[m_frameIndex].set;
        e.publishedScalars = e.frames[m_frameIndex].publishedScalars;
        e.publishedTextureFlags = e.frames[m_frameIndex].publishedTextureFlags;
        e.terrainLayersComplete = e.frames[m_frameIndex].terrainLayersComplete;
        e.hasTerrainLayerBindings = e.frames[m_frameIndex].hasTerrainLayerBindings;
        e.isDomainArray = e.frames[m_frameIndex].isDomainArray;
        e.doubleSided = e.key.doubleSided;
        e.alphaTestedShadow = e.key.alphaTestedShadow;
        e.executionClass = e.frames[m_frameIndex].executionClass;
        e.alphaMode = e.key.alphaMode;
        e.usesSceneRefraction = e.key.ubo.mraoUnlit.w < 0.5f
            && e.key.ubo.normalAlphaIor.z > MGFX_WATER_REFRACTION_IOR_EXCLUSIVE_MIN
            && e.key.ubo.transmissionVolume.x > 0.0f;
    }
    return e;
}

const MaterialEntry& MaterialLibrary::getForDraw(MaterialHandle handle) {
    if (!m_frameActive) throw std::logic_error("Material draw requires an active frame");
    const auto& e = get(handle);
    m_materials[handle].frozen = true;
    return e;
}

const MaterialEntry& MaterialLibrary::getForDraw(MaterialHandle handle, std::uint32_t frameSlot) {
    if (m_frameActive) return getForDraw(handle);
    auto& e = m_materials.at(handle);
    if (!e.frames.empty()) {
        const std::uint32_t slot = frameSlot < e.frames.size() ? frameSlot : 0u;
        publishFrame(e, slot);
        e.ubo = e.frames[slot].ubo.get();
        e.set = e.frames[slot].set;
        e.publishedScalars = e.frames[slot].publishedScalars;
        e.publishedTextureFlags = e.frames[slot].publishedTextureFlags;
        e.terrainLayersComplete = e.frames[slot].terrainLayersComplete;
        e.hasTerrainLayerBindings = e.frames[slot].hasTerrainLayerBindings;
        e.isDomainArray = e.frames[slot].isDomainArray;
        e.doubleSided = e.key.doubleSided;
        e.alphaTestedShadow = e.key.alphaTestedShadow;
        e.executionClass = e.frames[slot].executionClass;
        e.alphaMode = e.key.alphaMode;
        e.usesSceneRefraction = e.key.ubo.mraoUnlit.w < 0.5f
            && e.key.ubo.normalAlphaIor.z > MGFX_WATER_REFRACTION_IOR_EXCLUSIVE_MIN
            && e.key.ubo.transmissionVolume.x > 0.0f;
    }
    e.frozen = true;
    return e;
}

MaterialLibrary::~MaterialLibrary() {
    // Library/device must outlive all draws, as required by the owning Engine.
    for (auto& e : m_materials)
        for (auto& frame : e.frames)
            if (frame.set) m_descAlloc->free(frame.set);
}

} // namespace mgfx
