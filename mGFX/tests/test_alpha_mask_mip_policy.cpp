#include "mgfx/pbr/Material.h"
#include "mgfx/pbr/MaterialMix.h"
#include "mgfx/pbr/MaterialPack.h"

#include <limits>
#include <stdexcept>

namespace pbr = mgfx::pbr;

int main() {
    pbr::Material material{};
    if (pbr::pack(material).normalAlphaIor.y != pbr::kAlphaCutoffDisabled) return 1;
    material.alphaMode = pbr::AlphaMode::Mask;
    material.alphaCutoff = 0.5f;
    const float adaptive = pbr::pack(material).normalAlphaIor.y;
    if (adaptive != 0.5f || pbr::isCoveragePreservedAlphaMaskCutoff(adaptive) ||
        pbr::decodeAlphaMaskCutoff(adaptive) != 0.5f) return 2;
    material.alphaMaskMipPolicy = pbr::AlphaMaskMipPolicy::CoveragePreserved;
    const float fixed = pbr::pack(material).normalAlphaIor.y;
    if (fixed != 2.5f || !pbr::isCoveragePreservedAlphaMaskCutoff(fixed) ||
        pbr::decodeAlphaMaskCutoff(fixed) != 0.5f) return 3;
    for (float cutoff : {0.0f, 1.0f}) {
        material.alphaCutoff = cutoff;
        const float encoded = pbr::pack(material).normalAlphaIor.y;
        if (pbr::decodeAlphaMaskCutoff(encoded) != cutoff ||
            !pbr::isCoveragePreservedAlphaMaskCutoff(encoded)) return 4;
    }
    for (float invalid : {-1.0f, 2.5f, std::numeric_limits<float>::quiet_NaN()}) {
        material.alphaCutoff = invalid;
        try { (void)pbr::pack(material); return 5; }
        catch (const std::invalid_argument&) {}
    }
    material.alphaCutoff = 0.5f;
    material.alphaMaskMipPolicy = static_cast<pbr::AlphaMaskMipPolicy>(255);
    try { (void)pbr::pack(material); return 6; }
    catch (const std::invalid_argument&) {}
    material.alphaMode = pbr::AlphaMode::Opaque;
    material.alphaCutoff = std::numeric_limits<float>::quiet_NaN();
    if (pbr::pack(material).normalAlphaIor.y != pbr::kAlphaCutoffDisabled) return 7;

    pbr::Material opaque{};
    pbr::Material mask{};
    mask.alphaMode = pbr::AlphaMode::Mask;
    mask.alphaCutoff = 0.5f;
    mask.alphaMaskMipPolicy = pbr::AlphaMaskMipPolicy::CoveragePreserved;
    const auto mixed = pbr::mix(opaque, mask, 0.6f, pbr::MixMask::Alpha);
    if (mixed.alphaMode != pbr::AlphaMode::Mask || mixed.alphaCutoff != 0.5f ||
        mixed.alphaMaskMipPolicy != pbr::AlphaMaskMipPolicy::CoveragePreserved ||
        pbr::pack(mixed).normalAlphaIor.y != 2.5f) return 8;
    const auto retained = pbr::mix(opaque, mask, 0.4f, pbr::MixMask::Alpha);
    if (retained.alphaMaskMipPolicy != pbr::AlphaMaskMipPolicy::Compensated) return 9;
    return 0;
}
