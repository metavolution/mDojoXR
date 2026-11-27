#pragma once
//
// mgfx/pbr/MaterialPack.h — sentinel-disciplined Material → GPU packing
//
// ─────────────────────────────────────────────────────────────────────────────
// MENTAL MODEL — the sentinel discipline
// ─────────────────────────────────────────────────────────────────────────────
//
// In an uber-shader, distinguish two very different kinds of condition:
//
//   * **BRDF contribution gates** should usually remain identity arithmetic.
//     Packing clearcoat=0, sheen=(0,0,0), transmission=0, etc. keeps the
//     surface equations simple and avoids feature-state combinatorics.
//
//   * **Resource-presence gates** may profitably branch. The texture-presence
//     word below is constant for an entire material draw, so neighbouring
//     fragments normally take the same path. Skipping an unauthored texture
//     fetch saves bandwidth/cache traffic without introducing the kind of
//     per-pixel divergence caused by data-dependent branches.
//
// The sentinel discipline therefore remains the scalar/lobe contract, while
// the presence word is the sampling contract. Together they give us:
//   1. one stable material ABI instead of a permutation explosion,
//   2. no texture() work for unauthored maps in the normal material path,
//   3. legacy / pre-extension assets retaining identity semantics, and
//   4. a locally testable `pack(Material{}) == identity()` CPU invariant.
//
// Adding a new KHR extension to mGFX is mechanical:
//   1. Add a `kFooIdentity` constant below.
//   2. Add a slot in `PackedMaterialUBO` (mind the std140 layout — every
//      vec3 rounds up to vec4 alignment in a UBO).
//   3. Write the one-line "pack" assignment in MaterialPack.cpp.
//   4. Add a row in the contract table at the bottom of this file.
//
// ─────────────────────────────────────────────────────────────────────────────
// std140 LAYOUT NOTES
// ─────────────────────────────────────────────────────────────────────────────
//
// The Vulkan UBO layout we pack into is std140. Two rules to remember:
//   * a vec3 is aligned and *padded* to vec4 (16 bytes) — never trust a
//     packed three-tuple,
//   * an array stride rounds up to 16 bytes per element.
//
// We sidestep the vec3-vs-vec4 trap by packing pairs of features into the
// xyzw of a single vec4 wherever they fit. Memory is the same; the layout
// is grep-able from the contract table.
//
// ─────────────────────────────────────────────────────────────────────────────
//
// References:
//   "Real Shading in Unreal Engine 4", Karis 2013      — Cook-Torrance, F0=0.04
//   glTF 2.0 + KHR_materials_* extensions               — sentinel semantics
//   docu/rendering-materials-lighting-explained.md      — original engine notes
//
#include "../math/Types.h"
#include "../MaterialFlagsContract.h"
#include <cstdint>

namespace mgfx::pbr {

struct Material;  // forward — defined in Material.h

// ─────────────────────────────────────────────────────────────────────────────
// Sentinel constants. Each is the "no-op" identity value that, when packed
// into the UBO and read by the shader, produces exactly the contribution a
// pre-extension Cook-Torrance pipeline would have produced.
// ─────────────────────────────────────────────────────────────────────────────

// alphaCutoff sentinel. Negative is nonsensical per glTF spec; the shader
// treats any value < 0 as "alpha mode is not MASK" and skips the discard.
inline constexpr float kAlphaCutoffDisabled = -1.0f;
// Packed MASK cutoffs in [0,1] use legacy derivative compensation. Mips
// authored to preserve alpha coverage encode their fixed cutoff in [2,3].
inline constexpr float kCoveragePreservedAlphaCutoffOffset = 2.0f;
[[nodiscard]] constexpr bool isCoveragePreservedAlphaMaskCutoff(float packed) noexcept {
    return packed >= kCoveragePreservedAlphaCutoffOffset;
}
[[nodiscard]] constexpr float decodeAlphaMaskCutoff(float packed) noexcept {
    return isCoveragePreservedAlphaMaskCutoff(packed)
        ? packed - kCoveragePreservedAlphaCutoffOffset : packed;
}
// Requires a finite cutoff in [0,1]; pack() validates active MASK values.
[[nodiscard]] constexpr float encodeAlphaMaskCutoff(float cutoff, bool coveragePreserved) noexcept {
    return coveragePreserved ? kCoveragePreservedAlphaCutoffOffset + cutoff : cutoff;
}

// "unmodified" defaults for KHR-extension scalars
inline constexpr float kEmissiveStrengthIdentity  = 1.0f;
inline constexpr float kNormalScaleIdentity       = 1.0f;
inline constexpr float kOcclusionStrengthIdentity = 1.0f;
inline constexpr float kUnlitFlagOff              = 0.0f;
inline constexpr float kUnlitFlagOn               = 1.0f;

// Specular workflow (KHR_materials_specular)
inline constexpr float kSpecularWeightIdentity    = 1.0f;

// Clearcoat (KHR_materials_clearcoat)
inline constexpr float kClearcoatIdentity          = 0.0f;
inline constexpr float kClearcoatRoughnessIdentity = 0.0f;
inline constexpr float kClearcoatNormalScaleId    = 1.0f;

// IOR (KHR_materials_ior). 1.5 reproduces the canonical dielectric F0=0.04
// when fed through the Schlick mapping in the shader, so it's the identity.
inline constexpr float kIorIdentity                = 1.5f;

// Sheen (KHR_materials_sheen)
inline constexpr math::vec3 kSheenColorIdentity    = math::vec3(0.0f);
inline constexpr float kSheenRoughnessIdentity     = 0.0f;

// Anisotropy (KHR_materials_anisotropy)
inline constexpr float kAnisotropyStrengthIdentity = 0.0f;
inline constexpr float kAnisotropyRotationIdentity = 0.0f;

// Iridescence (KHR_materials_iridescence)
inline constexpr float kIridescenceFactorIdentity  = 0.0f;
inline constexpr float kIridescenceIorIdentity     = 1.3f;     // air ≈ thin-film
inline constexpr float kIridescenceThicknessMin    = 100.0f;   // nm
inline constexpr float kIridescenceThicknessMax    = 400.0f;   // nm

// Transmission / Volume (KHR_materials_transmission, KHR_materials_volume)
inline constexpr float kTransmissionIdentity       = 0.0f;
inline constexpr float kThicknessIdentity          = 0.0f;
inline constexpr float kAttenuationDistanceInf     = 1.0e20f;  // ≈ ∞ in float
inline constexpr math::vec3 kAttenuationColorClear = math::vec3(1.0f);

// Phase 21.0 — Parallax Occlusion Mapping
inline constexpr float kParallaxHeightIdentity     = 0.0f;

// ─── Material texture-presence ABI ────────────────────────────────────────
//
// `PackedMaterialUBO::transmissionVolume.w` carries an integer bitfield in a
// float lane.  IEEE-754 float represents every integer exactly through 2^24,
// so the complete material surface fits without changing the UBO ABI.
//
// Bits 0–4 and 6–23 describe authored material texture presence/encoding and
// aliasing; bit 5 opts a height-field water material into receiver-depth
// optical approximation. Keep the two groups independently mutable.
inline constexpr std::uint32_t kMaterialTextureFlagNormal = MGFX_MATERIAL_FLAG_NORMAL;
inline constexpr std::uint32_t kMaterialTextureFlagClearcoatNormal = MGFX_MATERIAL_FLAG_CLEARCOAT_NORMAL;
inline constexpr std::uint32_t kMaterialTextureFlagNormalMean = MGFX_MATERIAL_FLAG_NORMAL_MEAN;
inline constexpr std::uint32_t kMaterialTextureFlagClearcoatNormalMean = MGFX_MATERIAL_FLAG_CLEARCOAT_NORMAL_MEAN;
inline constexpr std::uint32_t kMaterialTextureFlagMraoAlphaWetness = MGFX_MATERIAL_FLAG_MRAO_ALPHA_WETNESS;
inline constexpr std::uint32_t kMaterialFlagSceneDepthWater = MGFX_MATERIAL_FLAG_SCENE_DEPTH_WATER;
inline constexpr std::uint32_t kMaterialTextureFlagAlbedo = MGFX_MATERIAL_FLAG_ALBEDO;
inline constexpr std::uint32_t kMaterialTextureFlagMrao = MGFX_MATERIAL_FLAG_METALLIC_ROUGHNESS;
inline constexpr std::uint32_t kMaterialTextureFlagOcclusion = MGFX_MATERIAL_FLAG_OCCLUSION;
inline constexpr std::uint32_t kMaterialTextureFlagEmissive = MGFX_MATERIAL_FLAG_EMISSIVE;
inline constexpr std::uint32_t kMaterialTextureFlagTransmission = MGFX_MATERIAL_FLAG_TRANSMISSION;
inline constexpr std::uint32_t kMaterialTextureFlagSpecular = MGFX_MATERIAL_FLAG_SPECULAR;
inline constexpr std::uint32_t kMaterialTextureFlagSpecularColor = MGFX_MATERIAL_FLAG_SPECULAR_COLOR;
inline constexpr std::uint32_t kMaterialTextureFlagThickness = MGFX_MATERIAL_FLAG_THICKNESS;
inline constexpr std::uint32_t kMaterialTextureFlagIridescence = MGFX_MATERIAL_FLAG_IRIDESCENCE;
inline constexpr std::uint32_t kMaterialTextureFlagIridescenceThickness = MGFX_MATERIAL_FLAG_IRIDESCENCE_THICKNESS;
inline constexpr std::uint32_t kMaterialTextureFlagSheenColor = MGFX_MATERIAL_FLAG_SHEEN_COLOR;
inline constexpr std::uint32_t kMaterialTextureFlagSheenRoughness = MGFX_MATERIAL_FLAG_SHEEN_ROUGHNESS;
inline constexpr std::uint32_t kMaterialTextureFlagClearcoat = MGFX_MATERIAL_FLAG_CLEARCOAT;
inline constexpr std::uint32_t kMaterialTextureFlagClearcoatRoughness = MGFX_MATERIAL_FLAG_CLEARCOAT_ROUGHNESS;
inline constexpr std::uint32_t kMaterialTextureFlagAnisotropy = MGFX_MATERIAL_FLAG_ANISOTROPY;
inline constexpr std::uint32_t kMaterialTextureFlagHeight = MGFX_MATERIAL_FLAG_HEIGHT;
inline constexpr std::uint32_t kMaterialTextureFlagWorldWetness = MGFX_MATERIAL_FLAG_WORLD_WETNESS;
inline constexpr std::uint32_t kMaterialTextureFlagOcclusionSharesMrao = MGFX_MATERIAL_FLAG_OCCLUSION_SHARES_MRAO;
inline constexpr std::uint32_t kMaterialTextureFlagMetallicRoughness = kMaterialTextureFlagMrao;
inline constexpr std::uint32_t kMaterialTextureFlagsMask = MGFX_MATERIAL_TEXTURE_FLAGS_MASK;
inline constexpr std::uint32_t kMaterialTextureFlagMask = kMaterialTextureFlagsMask;

static_assert((kMaterialTextureFlagsMask & kMaterialFlagSceneDepthWater) == 0u,
              "Scene-depth water bit must remain independent of texture flags");
static_assert(kMaterialTextureFlagsMask < (1u << 24),
              "Material texture flags must fit losslessly in IEEE-754 float24 mantissa");

[[nodiscard]] constexpr std::uint32_t mergeMaterialTextureFlags(std::uint32_t materialFlags,
                                                                std::uint32_t textureFlags) noexcept {
    return (materialFlags & ~kMaterialTextureFlagsMask) | (textureFlags & kMaterialTextureFlagsMask);
}

[[nodiscard]] constexpr float mergeMaterialTextureFlags(float materialFlags,
                                                         float textureFlags) noexcept {
    return static_cast<float>(mergeMaterialTextureFlags(
        static_cast<std::uint32_t>(materialFlags),
        static_cast<std::uint32_t>(textureFlags)));
}

inline constexpr std::uint32_t kMaterialExtWaterSolidTop = MGFX_MATERIAL_EXT_WATER_SOLID_TOP;
inline constexpr std::uint32_t kMaterialExtFlagMraoAlphaEmissiveMask = MGFX_MATERIAL_EXT_MRAO_ALPHA_EMISSIVE_MASK;
inline constexpr std::uint32_t kMaterialExtFlagToksvigRoughnessBaked = MGFX_MATERIAL_EXT_TOKSVIG_ROUGHNESS_BAKED;
inline constexpr std::uint32_t kMaterialExtTextureFlagsMask = MGFX_MATERIAL_EXT_TEXTURE_FLAGS_MASK;

[[nodiscard]] constexpr std::uint32_t mergeMaterialExtTextureFlags(std::uint32_t waterOpticsW,
                                                                   std::uint32_t extTextureFlags) noexcept {
    return (waterOpticsW & ~kMaterialExtTextureFlagsMask) | (extTextureFlags & kMaterialExtTextureFlagsMask);
}

[[nodiscard]] constexpr float mergeMaterialExtTextureFlags(float waterOpticsW,
                                                           float extTextureFlags) noexcept {
    return static_cast<float>(mergeMaterialExtTextureFlags(
        static_cast<std::uint32_t>(waterOpticsW >= 0.0f ? waterOpticsW + 0.5f : 0.0f),
        static_cast<std::uint32_t>(extTextureFlags >= 0.0f ? extTextureFlags + 0.5f : 0.0f)));
}

// ─────────────────────────────────────────────────────────────────────────────
// PackedMaterialUBO — exactly the std140 layout the fragment shader sees.
//
// Every vec4 packs related fields together so the shader can read them in
// one fetch. The contract table at the bottom tells you what each xyzw
// component means; the shader-side declaration must match this layout
// member-for-member.
// ─────────────────────────────────────────────────────────────────────────────
struct PackedMaterialUBO {
    math::vec4 baseColorFactor;        // xyz = albedo (linear), w = alpha
    math::vec4 mraoUnlit;              // x=metallic, y=roughness, z=occlusion, w=unlit
    math::vec4 emissive;               // xyz=color (linear), w=emissiveStrength
    math::vec4 normalAlphaIor;         // x=normalScale, y=encoded alphaCutoff, z=ior, w=specularWeight
    math::vec4 specularColorClearcoat; // xyz=specularColor (tint), w=clearcoat
    math::vec4 ccSheenAniso;           // x=clearcoatRoughness, y=anisoStrength, z=anisoRotation, w=clearcoatNormalScale
    math::vec4 sheenColorRoughness;    // xyz=sheenColor (linear), w=sheenRoughness
    math::vec4 iridescence;            // x=factor, y=ior, z=thicknessMin nm, w=thicknessMax nm
    math::vec4 transmissionVolume;     // x=transmission, y=thickness, z=attenuationDistance,
                                       // w=texture flags (bits 0–4, 6–23) and scene-depth water (bit 5)
    math::vec4 attenuationColor;       // xyz=attenuation color (linear), w=parallaxHeightScale
    math::vec4 waterScatter;           // xyz=natural water scatter tint, w=strength
    math::vec4 waterOptics;            // x=natural opt-in, y=medium enabled, z=debug mode, w=SurfaceWaterMode
};

static_assert(sizeof(PackedMaterialUBO) == 12 * 16,
              "PackedMaterialUBO must remain 12 vec4s for std140 stride safety");

// ─────────────────────────────────────────────────────────────────────────────
// Pack a host-side Material into the GPU UBO layout. Pure function: no
// renderer state, no logging. Active MASK cutoffs must be finite and in [0,1];
// otherwise pack throws std::invalid_argument. Inactive cutoffs are ignored.
// ─────────────────────────────────────────────────────────────────────────────
PackedMaterialUBO pack(const Material& m);

// Reference value of the packing of a default-constructed Material. Used
// by the regression test to assert that `pack(Material{}) == identity()`.
PackedMaterialUBO identity();

// ─────────────────────────────────────────────────────────────────────────────
// SENTINEL CONTRACT TABLE
// ─────────────────────────────────────────────────────────────────────────────
//
//  UBO field                           | Value         | Meaning
// -------------------------------------+---------------+-------------------------
//  baseColorFactor.xyz                 | (1,1,1)       | white albedo (no tint)
//  baseColorFactor.w                   | 1.0           | fully opaque
//  mraoUnlit.x       (metallic)        | 0.0           | dielectric
//  mraoUnlit.y       (roughness)       | 1.0           | fully rough
//  mraoUnlit.z       (occlusionStr)    | 1.0           | full AO effect
//                                      | 0.0           | AO disabled
//  mraoUnlit.w       (unlit)           | 0.0           | full BRDF path
//                                      | 1.0           | unlit (albedo+emissive)
//  emissive.xyz                        | (0,0,0)       | no emission
//  emissive.w        (strength)        | 1.0           | no HDR boost
//                                      | >1.0          | KHR_materials_emissive_strength
//  normalAlphaIor.x  (normalScale)     | 1.0           | unscaled bumps
//  normalAlphaIor.y  (alphaCutoff)     | -1.0          | not in MASK mode (no discard)
//                                      | [0,1]         | MASK threshold, compensated
//                                      | [2,3]         | fixed MASK threshold + 2
//  normalAlphaIor.z  (ior)             | 1.5           | dielectric F0=0.04
//  normalAlphaIor.w  (specularWeight)  | 1.0           | full F0 contribution
//  specularColorClearcoat.xyz          | (1,1,1)       | white specular tint
//  specularColorClearcoat.w (clearcoat)| 0.0           | no clearcoat lobe
//  ccSheenAniso.x  (clearcoatRough)    | 0.0           | mirror-smooth coat
//  ccSheenAniso.y  (anisoStrength)     | 0.0           | no anisotropy
//  ccSheenAniso.z  (anisoRotation)     | 0.0           | aligned to tangent
//  ccSheenAniso.w  (clearcoatNormScl)  | 1.0           | unscaled coat normal
//  sheenColorRoughness.xyz             | (0,0,0)       | no sheen lobe
//  sheenColorRoughness.w               | 0.0           | smooth sheen
//  iridescence.x   (factor)            | 0.0           | no thin-film
//  iridescence.y   (ior)               | 1.3           | thin-film IOR
//  iridescence.z   (thicknessMin nm)   | 100           | spec default
//  iridescence.w   (thicknessMax nm)   | 400           | spec default
//  transmissionVolume.x                | 0.0           | opaque
//  transmissionVolume.y (thickness)    | 0.0           | thin/no volume
//  transmissionVolume.z (attDist)      | ~∞ (1e20)     | no Beer-Lambert decay
//  transmissionVolume.w                | integer bits   | authored texture presence
//  attenuationColor.xyz                | (1,1,1)       | clear (no tint)
//  attenuationColor.w   (parallaxHeight) | 0.0         | no POM displacement
//  waterScatter                        | (0,0,0,0)     | no natural scatter
//  waterOptics.x                       | 0.0           | legacy optics
//  waterOptics.y                       | 1.0           | medium enabled
//  waterOptics.z                       | 0             | diagnostics off (1=receiver, 2=path, 3=transmittance)
//  waterOptics.w                       | 0             | authored alpha (1=solid top)
// ─────────────────────────────────────────────────────────────────────────────

}  // namespace mgfx::pbr
