// MaterialPack.cpp — Material → PackedMaterialUBO
//
// One pack site, one shape. Every assignment is a 1-line write of a
// material field into the std140 layout described in MaterialPack.h.
// If you find yourself adding logic here beyond direct assignment, ask
// whether it should live in the BRDF host reference instead.

#include "mgfx/pbr/MaterialPack.h"

#include "mgfx/pbr/Material.h"

#include <cmath>
#include <stdexcept>

namespace mgfx::pbr {

PackedMaterialUBO pack(const Material& m) {
    PackedMaterialUBO u{};

    u.baseColorFactor = m.baseColorFactor;

    u.mraoUnlit = math::vec4(
        m.metallic,
        m.roughness,
        m.occlusionStrength,
        m.unlit ? kUnlitFlagOn : kUnlitFlagOff);

    u.emissive = math::vec4(m.emissiveFactor, m.emissiveStrength);

    // alphaCutoff carries the "alpha mode" through the sentinel: -1 means
    // "not MASK, do not discard". MASK encodes its mip policy with its cutoff.
    if (m.alphaMode == AlphaMode::Mask &&
        (!std::isfinite(m.alphaCutoff) || m.alphaCutoff < 0.0f || m.alphaCutoff > 1.0f))
        throw std::invalid_argument("MASK alpha cutoff must be finite and in [0,1]");
    if (m.alphaMode == AlphaMode::Mask &&
        m.alphaMaskMipPolicy != AlphaMaskMipPolicy::Compensated &&
        m.alphaMaskMipPolicy != AlphaMaskMipPolicy::CoveragePreserved)
        throw std::invalid_argument("invalid MASK alpha mip policy");
    const float alphaCut = (m.alphaMode == AlphaMode::Mask)
                              ? encodeAlphaMaskCutoff(m.alphaCutoff,
                                    m.alphaMaskMipPolicy == AlphaMaskMipPolicy::CoveragePreserved)
                              : kAlphaCutoffDisabled;
    u.normalAlphaIor = math::vec4(m.normalScale, alphaCut, m.ior, m.specularWeight);

    u.specularColorClearcoat = math::vec4(m.specularColorFactor, m.clearcoatFactor);

    u.ccSheenAniso = math::vec4(
        m.clearcoatRoughnessFactor,
        m.anisotropyStrength,
        m.anisotropyRotation,
        m.clearcoatNormalScale);

    u.sheenColorRoughness = math::vec4(m.sheenColorFactor, m.sheenRoughnessFactor);

    u.iridescence = math::vec4(
        m.iridescenceFactor,
        m.iridescenceIor,
        m.iridescenceThicknessMin,
        m.iridescenceThicknessMax);

    u.transmissionVolume = math::vec4(
        m.transmissionFactor,
        m.thicknessFactor,
        m.attenuationDistance,
        m.sceneDepthWater ? static_cast<float>(kMaterialFlagSceneDepthWater) : 0.0f);

    u.attenuationColor = math::vec4(m.attenuationColor, m.parallaxHeightScale);
    u.waterScatter = math::vec4(m.waterScatterTint, m.waterScatterStrength);
    const float debug = waterOpticalDebugName(m.waterOpticalDebug).empty()
        ? 0.0f : static_cast<float>(m.waterOpticalDebug);
    const float surfaceMode = m.waterSurfaceMode == SurfaceWaterMode::SolidTop ? 1.0f : 0.0f;
    u.waterOptics = math::vec4(m.naturalWaterOptics ? 1.0f : 0.0f,
                               m.waterMediumEnabled ? 1.0f : 0.0f, debug, surfaceMode);

    return u;
}

PackedMaterialUBO identity() {
    return pack(Material{});
}

}  // namespace mgfx::pbr
