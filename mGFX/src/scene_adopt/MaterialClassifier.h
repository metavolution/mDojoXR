#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include "mgfx/MaterialLibrary.h"
#include "mgfx/scene/Scene.h"
#include "mgfx/scene/SceneHandle.h"
#include "mgfx/scene/TexturePayload.h"

namespace mgfx::scene_adopt {

struct DomainArrayCoalescingPlan;

struct MaterialTextureSlot {
    enum class MipUse : std::uint8_t {
        Color,
        BaseColor,
        Normal,
        ScalarNonGreen,
        ScalarGreen,
        RoughnessGreen,
        Data,
    };
    scene::TextureIndex     scene::MaterialDef::*    sceneField;
    pbr::TextureId          pbr::Material::*         pbrField;
    const vk::Image*        MaterialTextureInputs::* engineField;
    MipUse                  mipUse = MipUse::Data;
};

inline constexpr MaterialTextureSlot kMaterialTextureSlots[] = {
    // 5 standard PBR slots
    {&scene::MaterialDef::baseColor,               &pbr::Material::baseColorTex,            &MaterialTextureInputs::albedo,               MaterialTextureSlot::MipUse::BaseColor},
    {&scene::MaterialDef::normal,                  &pbr::Material::normalTex,               &MaterialTextureInputs::normal,               MaterialTextureSlot::MipUse::Normal},
    {&scene::MaterialDef::metallicRoughness,       &pbr::Material::metallicRoughnessTex,    &MaterialTextureInputs::mrao,                 MaterialTextureSlot::MipUse::RoughnessGreen},
    {&scene::MaterialDef::emissive,                &pbr::Material::emissiveTex,             &MaterialTextureInputs::emissive,             MaterialTextureSlot::MipUse::Color},
    {&scene::MaterialDef::occlusion,               &pbr::Material::occlusionTex,            &MaterialTextureInputs::occlusion,            MaterialTextureSlot::MipUse::ScalarNonGreen},
    // 12 KHR extension slots
    {&scene::MaterialDef::transmissionTex,         &pbr::Material::transmissionTex,         &MaterialTextureInputs::transmission,         MaterialTextureSlot::MipUse::ScalarNonGreen},
    {&scene::MaterialDef::specularTex,             &pbr::Material::specularTex,             &MaterialTextureInputs::specular,             MaterialTextureSlot::MipUse::ScalarNonGreen},
    {&scene::MaterialDef::specularColorTex,        &pbr::Material::specularColorTex,        &MaterialTextureInputs::specularColor,        MaterialTextureSlot::MipUse::Color},
    {&scene::MaterialDef::thicknessTex,            &pbr::Material::thicknessTex,            &MaterialTextureInputs::thickness,            MaterialTextureSlot::MipUse::ScalarGreen},
    {&scene::MaterialDef::iridescenceTex,          &pbr::Material::iridescenceTex,          &MaterialTextureInputs::iridescence,          MaterialTextureSlot::MipUse::ScalarNonGreen},
    {&scene::MaterialDef::iridescenceThicknessTex, &pbr::Material::iridescenceThicknessTex, &MaterialTextureInputs::iridescenceThickness, MaterialTextureSlot::MipUse::ScalarGreen},
    {&scene::MaterialDef::sheenColorTex,           &pbr::Material::sheenColorTex,           &MaterialTextureInputs::sheenColor,           MaterialTextureSlot::MipUse::Color},
    {&scene::MaterialDef::sheenRoughnessTex,       &pbr::Material::sheenRoughnessTex,       &MaterialTextureInputs::sheenRoughness,       MaterialTextureSlot::MipUse::Data},
    {&scene::MaterialDef::clearcoatTex,            &pbr::Material::clearcoatTex,            &MaterialTextureInputs::clearcoat,            MaterialTextureSlot::MipUse::ScalarNonGreen},
    {&scene::MaterialDef::clearcoatRoughnessTex,   &pbr::Material::clearcoatRoughnessTex,   &MaterialTextureInputs::clearcoatRoughness,   MaterialTextureSlot::MipUse::RoughnessGreen},
    {&scene::MaterialDef::clearcoatNormalTex,      &pbr::Material::clearcoatNormalTex,      &MaterialTextureInputs::clearcoatNormal,      MaterialTextureSlot::MipUse::Normal},
    {&scene::MaterialDef::anisotropyTex,           &pbr::Material::anisotropyTex,           &MaterialTextureInputs::anisotropy,           MaterialTextureSlot::MipUse::Data},
};

enum class TextureMipReduction : std::uint8_t {
    None = 0,
    Color = 1,
    NormalMean = 2,
    LinearScalars = 3,
    GreenRoughness = 4,
};

// Aggregates every material reference to each texture source. A texture
// selects NormalMean only when EVERY material reference is a normal slot
// (base or clearcoat normal), its role is Normal, !sRGB, and mip filtering is enabled.
[[nodiscard]] std::vector<TextureMipReduction> classifyTextureMipReductions(
    const scene::Scene& source);

// Reuse one resolved material-use snapshot for mip and normal-encoding decisions.
[[nodiscard]] std::vector<scene::TextureNormalEncoding> selectSceneNormalMipEncodings(
    std::span<const TextureMipReduction> reductions,
    bool adoptNormalMeanMips);

[[nodiscard]] std::vector<scene::TextureNormalEncoding> selectSceneNormalMipEncodings(
    const scene::Scene& source,
    bool adoptNormalMeanMips);

[[nodiscard]] pbr::Material translateMaterial(const scene::MaterialDef& md);

[[nodiscard]] std::shared_ptr<const scene::MaterialTextureAssignments>
acceptedMaterialTextureAssignments(
    const scene::Scene& source,
    const scene::SceneHandle& handle);

void publishAdoptedMaterials(
    const scene::Scene& source,
    MaterialLibrary* matLib,
    scene::SceneHandle& handle,
    std::span<const scene::TextureNormalEncoding> textureNormalEncodings = {},
    const DomainArrayCoalescingPlan* domainArrayPlan = nullptr);

} // namespace mgfx::scene_adopt
