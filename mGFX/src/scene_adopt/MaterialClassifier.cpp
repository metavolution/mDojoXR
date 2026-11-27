#include "MaterialClassifier.h"
#include "TextureAdoptionPlan.h"

#include <iterator>

#include "mgfx/vk/Image.h"

namespace mgfx::scene_adopt {

std::vector<TextureMipReduction> classifyTextureMipReductions(const scene::Scene& s) {
    constexpr std::uint8_t colorUse = 1U, normalUse = 2U, blockedUse = 4U;
    constexpr std::uint8_t scalarUse = 8U, linearGreenUse = 16U, roughGreenUse = 32U;
    constexpr std::uint8_t scalarMask = scalarUse | linearGreenUse | roughGreenUse;
    std::vector<std::uint8_t> uses(s.textures.size(), 0);
    for (const auto& material : s.materials) {
        for (const auto& slot : kMaterialTextureSlots) {
            const auto index = material.*slot.sceneField;
            if (index < 0 || static_cast<std::size_t>(index) >= uses.size()) continue;
            std::uint8_t use = blockedUse;
            switch (slot.mipUse) {
                case MaterialTextureSlot::MipUse::Color: use = colorUse; break;
                case MaterialTextureSlot::MipUse::BaseColor:
                    if (material.alphaMode == scene::AlphaMode::Opaque) use = colorUse;
                    break;
                case MaterialTextureSlot::MipUse::Normal: use = normalUse; break;
                case MaterialTextureSlot::MipUse::ScalarNonGreen: use = scalarUse; break;
                case MaterialTextureSlot::MipUse::ScalarGreen: use = linearGreenUse; break;
                case MaterialTextureSlot::MipUse::RoughnessGreen: use = roughGreenUse; break;
                case MaterialTextureSlot::MipUse::Data: break;
            }
            uses[static_cast<std::size_t>(index)] |= use;
        }
    }
    std::vector<TextureMipReduction> result(s.textures.size(), TextureMipReduction::None);
    for (std::size_t i = 0; i < result.size(); ++i) {
        const auto& source = s.textures[i];
        const bool color = source.role == scene::TextureSource::Role::Color
            || source.role == scene::TextureSource::Role::LinearColor;
        const bool mipFilter = source.mip == scene::TextureSource::MipFilter::Linear
            || source.mip == scene::TextureSource::MipFilter::Nearest;
        if (!mipFilter) continue;
        if (uses[i] == colorUse && color) {
            result[i] = TextureMipReduction::Color;
        } else if (uses[i] == normalUse &&
                   source.role == scene::TextureSource::Role::Normal &&
                   !source.sRGB) {
            result[i] = TextureMipReduction::NormalMean;
        } else if (uses[i] != 0 && (uses[i] & ~scalarMask) == 0 &&
                   source.role == scene::TextureSource::Role::ScalarData &&
                   !source.sRGB) {
            const bool roughGreen = (uses[i] & roughGreenUse) != 0;
            const bool linearGreen = (uses[i] & linearGreenUse) != 0;
            if (!(roughGreen && linearGreen)) {
                result[i] = roughGreen
                    ? TextureMipReduction::GreenRoughness
                    : TextureMipReduction::LinearScalars;
            }
        }
    }
    return result;
}

std::vector<scene::TextureNormalEncoding> selectSceneNormalMipEncodings(
    std::span<const TextureMipReduction> reductions,
    bool adoptNormalMeanMips) {
    std::vector<scene::TextureNormalEncoding> encodings(
        reductions.size(), scene::TextureNormalEncoding::Direction);
    if (!adoptNormalMeanMips) return encodings;
    for (std::size_t i = 0; i < reductions.size(); ++i) {
        if (reductions[i] == TextureMipReduction::NormalMean) {
            encodings[i] = scene::TextureNormalEncoding::Rgba8Mean;
        }
    }
    return encodings;
}

std::vector<scene::TextureNormalEncoding> selectSceneNormalMipEncodings(
    const scene::Scene& source,
    bool adoptNormalMeanMips) {
    if (!adoptNormalMeanMips) {
        return std::vector<scene::TextureNormalEncoding>(
            source.textures.size(), scene::TextureNormalEncoding::Direction);
    }
    const auto reductions = classifyTextureMipReductions(source);
    return selectSceneNormalMipEncodings(reductions, true);
}

pbr::Material translateMaterial(const scene::MaterialDef& md) {
    pbr::Material pm;
    pm.baseColorFactor   = md.baseColorFactor;
    pm.metallic          = md.metallicFactor;
    pm.roughness         = md.roughnessFactor;
    pm.normalScale       = md.normalScale;
    pm.occlusionStrength = md.occlusionStrength;
    pm.emissiveFactor    = md.emissiveFactor;
    pm.emissiveStrength  = md.emissiveStrength;

    switch (md.alphaMode) {
        case scene::AlphaMode::Opaque:
            pm.alphaMode   = pbr::AlphaMode::Opaque;
            break;
        case scene::AlphaMode::Mask:
            pm.alphaMode   = pbr::AlphaMode::Mask;
            pm.alphaCutoff = md.alphaCutoff;
            break;
        case scene::AlphaMode::Blend:
            pm.alphaMode   = pbr::AlphaMode::Blend;
            break;
    }

    pm.unlit                    = md.unlit;
    pm.analyticUnlitGuides      = md.analyticUnlitGuides;
    pm.doubleSided              = md.doubleSided;
    pm.ior                      = md.ior;
    pm.transmissionFactor       = md.transmission;
    pm.thicknessFactor          = md.thickness;
    pm.clearcoatFactor          = md.clearcoat;
    pm.clearcoatRoughnessFactor = md.clearcoatRoughness;

    pm.iridescenceFactor       = md.iridescenceFactor;
    pm.iridescenceIor          = md.iridescenceIor;
    pm.iridescenceThicknessMin = md.iridescenceThicknessMin;
    pm.iridescenceThicknessMax = md.iridescenceThicknessMax;

    pm.specularWeight       = md.specularWeight;
    pm.specularColorFactor  = md.specularColorFactor;
    pm.sheenColorFactor     = md.sheenColorFactor;
    pm.sheenRoughnessFactor = md.sheenRoughnessFactor;
    pm.anisotropyStrength   = md.anisotropyStrength;
    pm.anisotropyRotation   = md.anisotropyRotation;
    pm.attenuationDistance  = md.attenuationDistance;
    pm.attenuationColor     = md.attenuationColor;

    for (const auto& slot : kMaterialTextureSlots) {
        const scene::TextureIndex src = md.*slot.sceneField;
        if (src != scene::kNoTexture && src >= 0) {
            pm.*slot.pbrField = static_cast<pbr::TextureId>(src + 1);
        }
    }

    return pm;
}

std::shared_ptr<const scene::MaterialTextureAssignments>
acceptedMaterialTextureAssignments(
    const scene::Scene& source,
    const scene::SceneHandle& handle) {
    using Facts = scene::MaterialTextureAssignments;
    static_assert(Facts::kBindings == pbr::kImplementedMaterialTextureSamplerCount);
    static_assert(std::size(kMaterialTextureSlots) + 1 == Facts::kBindings,
                  "Imported slot inventory must explicitly leave only height unbound");
    static_assert([] {
        if (std::size(pbr::kMaterialTextureSlots) != Facts::kBindings) return false;
        for (std::size_t i = 0; i < Facts::kBindings; ++i) {
            if (pbr::kMaterialTextureSlots[i].binding != i + 1 ||
                pbr::kMaterialTextureSlots[i].state != pbr::MaterialTextureSlotState::Implemented)
                return false;
        }
        return pbr::kHeightBinding == Facts::kBindings;
    }(), "Assignment schema requires the ordered binding 1..18 inventory");

    auto facts = std::make_shared<Facts>();
    facts->textureSlots = source.textures.size();
    facts->materialSlots = source.materials.size();
    auto unknown = [&facts]() -> std::shared_ptr<const Facts> {
        facts->textures.clear();
        facts->materials.clear();
        return facts;
    };
    if (source.textures.size() > Facts::kMaxTextures ||
        source.materials.size() > Facts::kMaxMaterials || !handle.textures ||
        handle.textures->size() != source.textures.size() ||
        handle.materials.size() != source.materials.size() ||
        (!source.materials.empty() && !handle.m_matLib)) return unknown();

    facts->textures.reserve(source.textures.size());
    facts->materials.reserve(source.materials.size());
    for (const auto& image : *handle.textures) {
        const auto* sampler = image ? image->samplerState() : nullptr;
        if (!sampler || !sampler->valid() || image->format() == VK_FORMAT_UNDEFINED ||
            image->mipLevels() == 0 || image->mipLevels() > 32) return unknown();
        facts->textures.push_back({image->format(), image->mipLevels(), *sampler});
    }
    for (std::size_t i = 0; i < source.materials.size(); ++i) {
        Facts::Material assignments;
        assignments.fill(scene::kNoTexture);
        const auto& accepted = handle.m_matLib->get(handle.materials[i]).key;
        for (std::size_t slot = 0; slot < Facts::kBindings; ++slot) {
            const auto index = slot < std::size(kMaterialTextureSlots)
                ? source.materials[i].*kMaterialTextureSlots[slot].sceneField : scene::kNoTexture;
            const vk::Image* expected = nullptr;
            if (index != scene::kNoTexture) {
                if (index < 0 || static_cast<std::size_t>(index) >= handle.textures->size())
                    return unknown();
                expected = (*handle.textures)[static_cast<std::size_t>(index)].get();
            }
            if (accepted.textures[slot] != expected) return unknown();
            assignments[slot] = index;
        }
        facts->materials.push_back(assignments);
    }
    facts->known = true;
    return facts;
}

void publishAdoptedMaterials(
    const scene::Scene& source,
    MaterialLibrary* matLib,
    scene::SceneHandle& handle,
    std::span<const scene::TextureNormalEncoding> textureNormalEncodings,
    const DomainArrayCoalescingPlan* domainArrayPlan) {
    auto resolveTex = [&handle](scene::TextureIndex idx) -> const vk::Image* {
        if (idx == scene::kNoTexture || idx < 0) return nullptr;
        const auto u = static_cast<std::size_t>(idx);
        if (u >= handle.textures->size() || !(*handle.textures)[u]) return nullptr;
        return (*handle.textures)[u].get();
    };
    auto resolveNormalEncoding = [&](scene::TextureIndex idx) -> NormalMapEncoding {
        const auto* image = resolveTex(idx);
        if (!image || image->mipLevels() <= 1 || idx < 0) return NormalMapEncoding::Direction;
        const auto u = static_cast<std::size_t>(idx);
        if (u < textureNormalEncodings.size() &&
            textureNormalEncodings[u] == scene::TextureNormalEncoding::Rgba8Mean) {
            return NormalMapEncoding::Rgba8Mean;
        }
        return NormalMapEncoding::Direction;
    };

    handle.m_matLib = matLib;
    handle.materials.reserve(source.materials.size());
    for (const auto& md : source.materials) {
        const pbr::Material pm = translateMaterial(md);
        MaterialTextureInputs tex;
        for (const auto& slot : kMaterialTextureSlots) {
            tex.*slot.engineField = resolveTex(md.*slot.sceneField);
        }
        tex.normalEncoding = resolveNormalEncoding(md.normal);
        tex.clearcoatNormalEncoding = resolveNormalEncoding(md.clearcoatNormalTex);
        if (tex.mrao) {
            if (md.mraoAlphaEmissiveMask) {
                tex.mraoAlpha = MraoAlphaMeaning::EmissiveMask;
            }
            tex.toksvigRoughnessBaked = md.toksvigRoughnessBaked;
        }
        handle.materials.push_back(handle.m_matLib->createMaterial(pm, tex));
    }
    handle.materialTextureAssignments = acceptedMaterialTextureAssignments(source, handle);

    if (domainArrayPlan && domainArrayPlan->active() &&
        (handle.staticInstancesAffine64 || handle.hasDomainArrayStaticBatches())) {
        handle.domainArrayMaterials.reserve(domainArrayPlan->groups.size());
        for (const auto& group : domainArrayPlan->groups) {
            std::vector<DomainMaterialSliceInput> slices;
            slices.reserve(group.materialIndices.size());
            for (const std::uint32_t matIdx : group.materialIndices) {
                const auto& md = source.materials[matIdx];
                DomainMaterialSliceInput slice{};
                slice.material = translateMaterial(md);
                for (const auto& slot : kMaterialTextureSlots) {
                    slice.textures.*slot.engineField = resolveTex(md.*slot.sceneField);
                }
                slice.textures.normalEncoding = resolveNormalEncoding(md.normal);
                slice.textures.clearcoatNormalEncoding = resolveNormalEncoding(md.clearcoatNormalTex);
                if (slice.textures.mrao) {
                    if (md.mraoAlphaEmissiveMask) {
                        slice.textures.mraoAlpha = MraoAlphaMeaning::EmissiveMask;
                    }
                    slice.textures.toksvigRoughnessBaked = md.toksvigRoughnessBaked;
                }
                if (const auto* img = resolveTex(md.baseColor)) {
                    slice.albedoLayer = img->baseArrayLayer();
                }
                if (const auto* img = resolveTex(md.normal)) {
                    slice.normalLayer = img->baseArrayLayer();
                }
                if (const auto* img = resolveTex(md.metallicRoughness)) {
                    slice.mraoLayer = img->baseArrayLayer();
                }
                slices.push_back(slice);
            }
            handle.domainArrayMaterials.push_back(
                handle.m_matLib->createDomainArrayMaterial(
                    slices,
                    group.doubleSided,
                    group.albedoArrayOwner,
                    group.normalArrayOwner,
                    group.mraoArrayOwner));
        }
    }
}

} // namespace mgfx::scene_adopt
