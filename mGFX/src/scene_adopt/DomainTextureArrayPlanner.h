#pragma once

#include "TextureAdoptionPlan.h"

namespace mgfx::scene_adopt {

// Returns true when an authored scene material belongs to the OpaqueUnlitTextured
// static Affine64 domain-array path (separate from CorePbr, DigitalPanel, and
// analyticUnlitGuides).
[[nodiscard]] inline bool isOpaqueUnlitTexturedDomainArrayCandidate(
        const scene::MaterialDef& md) noexcept {
    if (md.alphaMode != scene::AlphaMode::Opaque || !md.unlit || md.analyticUnlitGuides) {
        return false;
    }
    if (md.baseColor == scene::kNoTexture) {
        return false;
    }
    if (md.metallicRoughness != scene::kNoTexture ||
        md.normal != scene::kNoTexture ||
        md.occlusion != scene::kNoTexture) {
        return false;
    }
    for (const scene::TextureIndex ext : {
             md.emissive, md.transmissionTex, md.specularTex, md.specularColorTex,
             md.thicknessTex, md.iridescenceTex, md.iridescenceThicknessTex,
             md.sheenColorTex, md.sheenRoughnessTex, md.clearcoatTex,
             md.clearcoatRoughnessTex, md.clearcoatNormalTex, md.anisotropyTex}) {
        if (ext != scene::kNoTexture) {
            return false;
        }
    }
    return true;
}

// Plans separate CorePbr and OpaqueUnlitTextured VK_IMAGE_VIEW_TYPE_2D_ARRAY
// domain-material groups for static Affine64 batches without mixing domains.
[[nodiscard]] DomainArrayCoalescingPlan buildDomainTextureArrayPlan(
    const scene::Scene& s,
    vk::Context& ctx,
    QualityTier qualityTier,
    const TextureAdoptionLimits& limits,
    bool allowCoreDomainArray,
    bool allowTexturedUnlitDomainArray);

}  // namespace mgfx::scene_adopt
