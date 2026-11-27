#pragma once
//
// mgfx/pbr/MaterialMix.h — host-side Material interpolation primitive
//
// ─────────────────────────────────────────────────────────────────────────────
// MENTAL MODEL — what mix() is for
// ─────────────────────────────────────────────────────────────────────────────
//
// Many AAA real-time effects are conceptually a smooth time-varying
// transition between two endpoint surface states:
//
//     wet → dry       (Spider-Man / Days Gone rain)
//     clean → grimy   (Horizon weathering, dust accumulation)
//     dim → glowing   (HUD activation, magic charge-up)
//     iridescent surge over a metal under stress / heat
//
// Implementing each effect as ad-hoc field mutation on a live `Material`
// scales poorly across many concurrent transitions and tangles the
// "what does this surface look like" data with "how is it changing".
// Treating the transition as a pure value `mix(a, b, t)` between two
// authored Materials keeps state, persistence, and replay tractable, and
// composes cleanly with the existing `pbr::preset::*` library — every
// named surface becomes a valid endpoint for any effect.
//
// `mix()` returns a `Material` that the renderer treats indistinguishably
// from any authored Material: `pack()`, the BRDF, descriptor wiring, and
// the slot table are all unchanged. The interpolator does the right
// thing per field type:
//
//   * Continuous  (float / vec3 / vec4)
//       Linear lerp via glm::mix — smooth across the full transition.
//   * Step-valued (AlphaMode / bool / TextureId)
//       Switch at t > 0.5. There is no smooth blend for descriptor
//       handles or enum branches; cross-faded textures need a compositor
//       pass and are out of scope for this pure-host primitive.
//
// SENTINEL PRESERVATION (P1)
// ──────────────────────────
// If field F is at its sentinel-identity value in *both* a and b, the
// lerp result is also at that sentinel — every shader bit-identical
// bypass branch stays hot throughout the transition. Concretely:
// if neither endpoint authors iridescence (factor = 0 in both), the
// interpolated material's iridescence factor is 0 for all t, so
// mesh.frag's `iridFactor > 0` gate is never opened mid-transition.
//
// MASKED MIX
// ──────────
// `mix(a, b, t, mask)` restricts interpolation to a chosen sub-system
// (surface / emission / specular / coats / aniso / iridescence /
// volume / alpha / textures). Unmixed fields are taken verbatim from
// `a`. Effects compose: a single surface can crossfade emission while
// holding its physical surface params constant, or evolve volume
// transmission while leaving the dielectric f0 anchored. Host-side raster
// metadata such as double-sided culling remains step-valued and outside the
// packed material UBO, but it still participates in full material mixes.
//

#include <cmath>
#include <cstdint>

#include "../math/Types.h"
#include "Material.h"

#include <glm/glm.hpp>  // glm::mix for vec3/vec4

namespace mgfx::pbr {

// ─── MixMask ──────────────────────────────────────────────────────────────
// Sub-system selection bitfield. Each bit names one independently-mixable
// region of the Material struct so callers can compose effects without
// disturbing other lobes. `MixMask::All` is the default for the simple
// overload (full crossfade).
enum class MixMask : std::uint32_t {
    None        = 0,
    Surface     = 1u << 0,  // baseColorFactor, metallic, roughness, normalScale, occlusionStrength
    Emission    = 1u << 1,  // emissiveFactor, emissiveStrength
    Specular    = 1u << 2,  // specularColorFactor, specularWeight, ior
    Coats       = 1u << 3,  // clearcoat*, sheen*
    Aniso       = 1u << 4,  // anisotropyStrength, anisotropyRotation
    Iridescence = 1u << 5,  // iridescenceFactor, iridescenceIor, thicknessMin/Max
    Volume      = 1u << 6,  // transmissionFactor, thicknessFactor, attenuation*
    Alpha       = 1u << 7,  // alphaMode, alphaCutoff, mip policy, unlit
    Textures    = 1u << 8,  // every TextureId field (step at 0.5 — no smooth blend)
    Raster      = 1u << 9,  // host-side raster metadata such as doubleSided
    All         = Surface | Emission | Specular | Coats | Aniso |
                  Iridescence | Volume | Alpha | Textures | Raster,
};

constexpr MixMask operator|(MixMask a, MixMask b) noexcept {
    return static_cast<MixMask>(static_cast<std::uint32_t>(a) |
                                 static_cast<std::uint32_t>(b));
}
constexpr MixMask operator&(MixMask a, MixMask b) noexcept {
    return static_cast<MixMask>(static_cast<std::uint32_t>(a) &
                                 static_cast<std::uint32_t>(b));
}
constexpr bool    anyOf(MixMask v, MixMask flag) noexcept {
    return (static_cast<std::uint32_t>(v) &
            static_cast<std::uint32_t>(flag)) != 0u;
}

namespace detail {

// Clamp to [0,1] before lerping. Out-of-range t is a caller bug, but the
// host primitive must remain total — a NaN here would silently corrupt
// every downstream BRDF read.
constexpr float clamp01(float t) noexcept {
    return t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
}
template <typename T>
constexpr T stepHalf(const T& a, const T& b, float t) noexcept {
    return (t > 0.5f) ? b : a;
}

template <typename Mat>
inline void mixWaterOptics(Mat& r, const Mat& a, const Mat& b, float u) noexcept {
    if constexpr (requires {
        r.sceneDepthWater;
        r.naturalWaterOptics;
        r.waterMediumEnabled;
        r.waterOpticalDebug;
        r.waterScatterTint;
        r.waterScatterStrength;
    }) {
        r.sceneDepthWater = stepHalf(a.sceneDepthWater, b.sceneDepthWater, u);
        r.naturalWaterOptics = stepHalf(a.naturalWaterOptics, b.naturalWaterOptics, u);
        r.waterMediumEnabled = stepHalf(a.waterMediumEnabled, b.waterMediumEnabled, u);
        r.waterOpticalDebug = stepHalf(a.waterOpticalDebug, b.waterOpticalDebug, u);
        r.waterScatterTint = glm::mix(a.waterScatterTint, b.waterScatterTint, u);
        r.waterScatterStrength = std::lerp(a.waterScatterStrength, b.waterScatterStrength, u);
    }
    if constexpr (requires { r.waterSurfaceMode; }) {
        r.waterSurfaceMode = stepHalf(a.waterSurfaceMode, b.waterSurfaceMode, u);
    }
}

}  // namespace detail

// ─── Masked crossfade (primary entry point) ───────────────────────────────
// Unmixed fields are taken verbatim from `a` so calling
// `mix(a, b, t, MixMask::None)` returns `a` unchanged for any t — useful
// in dispatcher code that builds a mask conditionally.
inline Material mix(const Material& a, const Material& b, float t,
                     MixMask mask) noexcept {
    using detail::clamp01;
    using detail::stepHalf;

    const float u = clamp01(t);
    Material r = a;

    if (anyOf(mask, MixMask::Surface)) {
        r.baseColorFactor   = glm::mix(a.baseColorFactor,   b.baseColorFactor,   u);
        r.metallic          = std::lerp(a.metallic,             b.metallic,          u);
        r.roughness         = std::lerp(a.roughness,            b.roughness,         u);
        r.normalScale       = std::lerp(a.normalScale,          b.normalScale,       u);
        r.occlusionStrength = std::lerp(a.occlusionStrength,    b.occlusionStrength, u);
    }
    if (anyOf(mask, MixMask::Emission)) {
        r.emissiveFactor   = glm::mix(a.emissiveFactor,   b.emissiveFactor,   u);
        r.emissiveStrength = std::lerp(a.emissiveStrength,    b.emissiveStrength, u);
    }
    if (anyOf(mask, MixMask::Specular)) {
        r.specularColorFactor = glm::mix(a.specularColorFactor,
                                          b.specularColorFactor, u);
        r.specularWeight      = std::lerp(a.specularWeight, b.specularWeight, u);
        r.ior                 = std::lerp(a.ior,            b.ior,            u);
    }
    if (anyOf(mask, MixMask::Coats)) {
        r.clearcoatFactor          = std::lerp(a.clearcoatFactor,
                                            b.clearcoatFactor,          u);
        r.clearcoatRoughnessFactor = std::lerp(a.clearcoatRoughnessFactor,
                                            b.clearcoatRoughnessFactor, u);
        r.clearcoatNormalScale     = std::lerp(a.clearcoatNormalScale,
                                            b.clearcoatNormalScale,     u);
        r.sheenColorFactor         = glm::mix(a.sheenColorFactor,
                                               b.sheenColorFactor,        u);
        r.sheenRoughnessFactor     = std::lerp(a.sheenRoughnessFactor,
                                            b.sheenRoughnessFactor,     u);
    }
    if (anyOf(mask, MixMask::Aniso)) {
        r.anisotropyStrength = std::lerp(a.anisotropyStrength,
                                      b.anisotropyStrength, u);
        r.anisotropyRotation = std::lerp(a.anisotropyRotation,
                                      b.anisotropyRotation, u);
    }
    if (anyOf(mask, MixMask::Iridescence)) {
        r.iridescenceFactor       = std::lerp(a.iridescenceFactor,
                                           b.iridescenceFactor,       u);
        r.iridescenceIor           = std::lerp(a.iridescenceIor,
                                           b.iridescenceIor,           u);
        r.iridescenceThicknessMin = std::lerp(a.iridescenceThicknessMin,
                                           b.iridescenceThicknessMin, u);
        r.iridescenceThicknessMax = std::lerp(a.iridescenceThicknessMax,
                                           b.iridescenceThicknessMax, u);
    }
    if (anyOf(mask, MixMask::Volume)) {
        r.transmissionFactor  = std::lerp(a.transmissionFactor,
                                       b.transmissionFactor, u);
        r.thicknessFactor     = std::lerp(a.thicknessFactor,
                                       b.thicknessFactor,    u);
        r.attenuationDistance = std::lerp(a.attenuationDistance,
                                       b.attenuationDistance, u);
        r.attenuationColor    = glm::mix(a.attenuationColor,
                                          b.attenuationColor, u);
        detail::mixWaterOptics(r, a, b, u);
    }
    if (anyOf(mask, MixMask::Alpha)) {
        r.alphaMode   = stepHalf(a.alphaMode,   b.alphaMode,   u);
        // A non-MASK endpoint may carry the disabled sentinel. Do not blend
        // that sentinel into an active MASK cutoff during a mode transition.
        r.alphaCutoff = a.alphaMode == AlphaMode::Mask && b.alphaMode != AlphaMode::Mask
            ? a.alphaCutoff
            : b.alphaMode == AlphaMode::Mask && a.alphaMode != AlphaMode::Mask
                ? b.alphaCutoff : std::lerp(a.alphaCutoff, b.alphaCutoff, u);
        r.alphaMaskMipPolicy = stepHalf(a.alphaMaskMipPolicy, b.alphaMaskMipPolicy, u);
        r.unlit       = stepHalf(a.unlit,       b.unlit,       u);
    }
    if (anyOf(mask, MixMask::Raster)) {
        r.doubleSided = stepHalf(a.doubleSided, b.doubleSided, u);
    }
    if (anyOf(mask, MixMask::Textures)) {
        r.baseColorTex            = stepHalf(a.baseColorTex,            b.baseColorTex,            u);
        r.metallicRoughnessTex    = stepHalf(a.metallicRoughnessTex,    b.metallicRoughnessTex,    u);
        r.normalTex               = stepHalf(a.normalTex,               b.normalTex,               u);
        r.occlusionTex            = stepHalf(a.occlusionTex,            b.occlusionTex,            u);
        r.emissiveTex             = stepHalf(a.emissiveTex,             b.emissiveTex,             u);
        r.specularTex             = stepHalf(a.specularTex,             b.specularTex,             u);
        r.specularColorTex        = stepHalf(a.specularColorTex,        b.specularColorTex,        u);
        r.clearcoatTex            = stepHalf(a.clearcoatTex,            b.clearcoatTex,            u);
        r.clearcoatNormalTex      = stepHalf(a.clearcoatNormalTex,      b.clearcoatNormalTex,      u);
        r.sheenColorTex           = stepHalf(a.sheenColorTex,           b.sheenColorTex,           u);
        r.sheenRoughnessTex       = stepHalf(a.sheenRoughnessTex,       b.sheenRoughnessTex,       u);
        r.transmissionTex         = stepHalf(a.transmissionTex,         b.transmissionTex,         u);
        r.thicknessTex            = stepHalf(a.thicknessTex,            b.thicknessTex,            u);
        r.iridescenceTex          = stepHalf(a.iridescenceTex,          b.iridescenceTex,          u);
        r.iridescenceThicknessTex = stepHalf(a.iridescenceThicknessTex, b.iridescenceThicknessTex, u);
        r.clearcoatRoughnessTex   = stepHalf(a.clearcoatRoughnessTex,   b.clearcoatRoughnessTex,   u);
        r.anisotropyTex           = stepHalf(a.anisotropyTex,           b.anisotropyTex,           u);
    }

    return r;
}

// ─── Full crossfade (every sub-system) ───────────────────────────────────
inline Material mix(const Material& a, const Material& b, float t) noexcept {
    return mix(a, b, t, MixMask::All);
}

// ─── smoothstep convenience ──────────────────────────────────────────────
// Common animation use-case: drive the lerp with a smoothstep curve so
// transitions ease in/out instead of running at constant velocity. Reads
// at the call site like `pbr::mixSmooth(dry, wet, rainAmount)`.
inline Material mixSmooth(const Material& a, const Material& b,
                           float t) noexcept {
    const float u = detail::clamp01(t);
    const float s = u * u * (3.0f - 2.0f * u);   // smoothstep(0, 1, u)
    return mix(a, b, s);
}

inline Material mixSmooth(const Material& a, const Material& b, float t,
                           MixMask mask) noexcept {
    const float u = detail::clamp01(t);
    const float s = u * u * (3.0f - 2.0f * u);
    return mix(a, b, s, mask);
}

}  // namespace mgfx::pbr
