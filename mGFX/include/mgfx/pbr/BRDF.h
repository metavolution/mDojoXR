#pragma once
//
// mgfx/pbr/BRDF.h — host-side reference for the Cook-Torrance + KHR BRDF
//
// ─────────────────────────────────────────────────────────────────────────────
// MENTAL MODEL — what a BRDF computes
// ─────────────────────────────────────────────────────────────────────────────
//
// A bidirectional reflectance distribution function (BRDF) takes:
//
//     L      — direction *toward* the light source       (unit vector)
//     V      — direction *toward* the camera/viewer      (unit vector)
//     N      — surface normal                             (unit vector)
//     params — material properties (albedo, roughness, …)
//
// and returns:
//
//     ratio of *outgoing radiance toward V* to *incoming irradiance from L*.
//
// The render equation glues this together over every direction:
//
//     L_o = ∫ f_r(L, V, params) · L_i(L) · max(0, N·L) dL
//
// For point/directional lights this collapses to one evaluation per light;
// for IBL we use the split-sum approximation (see math/Sampling.h).
//
// Cook-Torrance is the **microfacet** family: the surface is statistically
// rough at sub-pixel scales, and the BRDF integrates over a distribution
// of tiny mirror-like facets. The big three terms are:
//
//     f_r = (D · G · F) / (4 · N·V · N·L)
//
//   D (Distribution)  — what fraction of facets point toward the half-vector?
//   G (Geometry)      — how much do facets shadow & mask each other?
//   F (Fresnel)       — what fraction of light reflects (vs. enters dielectric)?
//
// We implement:
//   * D = GGX/Trowbridge-Reitz with α = roughness² (Burley remap)
//   * G = Smith-Schlick-GGX, k = (r+1)²/8 for direct lighting,
//                            k = α²/2     for IBL prefilter
//   * F = Schlick approximation, F = F0 + (1-F0)·(1-cosθ)⁵
//
// Plus the KHR extension lobes (clearcoat, sheen, anisotropy, iridescence,
// transmission, volume) layered on top of the base lobe. Every extension
// is gated by a sentinel-disciplined factor that's identity-zero when off.
//
// ─────────────────────────────────────────────────────────────────────────────
//
// References:
//   Cook & Torrance, "A Reflectance Model for Computer Graphics", 1982
//   Walter et al., "Microfacet Models for Refraction through Rough Surfaces",
//                  EGSR 2007                              — GGX/Trowbridge-Reitz
//   Burley 2012, "Physically Based Shading at Disney"     — α = r² remap
//   Karis 2013, "Real Shading in Unreal Engine 4"         — split-sum IBL
//   Estevez & Kulla, "Production Friendly Microfacet Sheen BRDF", 2017
//   Belcour & Barla, "A Practical Extension to Microfacet Theory for the
//                     Modeling of Varying Iridescence", SIGGRAPH 2017
//
#include "../math/Types.h"

namespace mgfx::pbr {

// ─────────────────────────────────────────────────────────────────────────────
// Distribution term D — GGX / Trowbridge-Reitz
//
//      D(H) = α² / (π · ((N·H)² · (α² - 1) + 1)²)
//
// α = roughness² is the *Burley* remap: roughness slider → linear-feeling
// α. Without it, the slider's 0..1 range crowds all the action into the
// last 20%. Mathematically this is a stretched Cauchy (Lorentzian) — it
// has heavy tails, which is why GGX-shaded surfaces have those long
// glints around bright sources where Beckmann would have nothing.
// ─────────────────────────────────────────────────────────────────────────────
float D_GGX(float NoH, float alpha);

// ─────────────────────────────────────────────────────────────────────────────
// Geometry term G — Smith-Schlick-GGX
//
//      G(L, V, N) = G1(L) · G1(V)
//      G1(x)      = NoX / (NoX · (1 - k) + k)
//
// `k` re-maps roughness for the geometry term; the formula depends on
// whether we're shading a direct light (analytical L) or IBL (sampled L):
//
//      direct:  k = (r + 1)² / 8     where r = roughness
//      IBL:     k = α² / 2           where α = roughness²
//
// We expose two helpers; the BRDF caller picks based on context.
// ─────────────────────────────────────────────────────────────────────────────
float G_SmithGGX_Direct(float NoL, float NoV, float roughness);
float G_SmithGGX_IBL(float NoL, float NoV, float alpha);

// ─────────────────────────────────────────────────────────────────────────────
// Fresnel term F — Schlick approximation
//
//      F(cosθ) = F0 + (1 - F0) · (1 - cosθ)^5
//
// F0 is the reflectance at normal incidence:
//      dielectric: F0 = ((1-ior)/(1+ior))² × specularColor × specularWeight
//      metal:      F0 = albedo
// We lerp between them by metallic ∈ [0, 1].
// ─────────────────────────────────────────────────────────────────────────────
math::vec3 F_Schlick(float cosTheta, const math::vec3& F0);

// Roughness-aware Schlick — lifts the diffuse end for IBL split-sum.
// Karis 2013: max(F0, 1-roughness) replaces F0's tail behaviour for indirect.
math::vec3 F_SchlickRoughness(float cosTheta, const math::vec3& F0, float roughness);

// Compute F0 from material parameters.
// dielectric branch: F0 = ((1-ior)/(1+ior))² · specularColor · specularWeight
// metal branch:       F0 = baseColor
// then lerp by metallic.
math::vec3 computeF0(const math::vec3& baseColor,
                     float metallic,
                     float ior,
                     const math::vec3& specularColor,
                     float specularWeight);

// ─────────────────────────────────────────────────────────────────────────────
// Specular and diffuse base lobes
// ─────────────────────────────────────────────────────────────────────────────

// Cook-Torrance specular numerator divided by 4·N·V·N·L.
// Returns the spectral reflectance for the half-vector geometry implied
// by L, V, N. Caller multiplies by L_i · NoL (the rendering equation).
math::vec3 specularGGX(const math::vec3& N, const math::vec3& V, const math::vec3& L,
                       const math::vec3& F0, float roughness);

// Lambertian diffuse with the energy-conserving "1 - ks" gate:
//   diffuse = (1 - F) · (1 - metallic) · (albedo / π)
// We zero-out the diffuse lobe for metals (metallic=1) per the standard
// PBR convention; conductors reflect all incident light, none transmits.
math::vec3 diffuseLambert(const math::vec3& albedo,
                          const math::vec3& F,
                          float metallic);

// ─────────────────────────────────────────────────────────────────────────────
// KHR extension lobes — each is a separable contribution layered on top
// of the base lobe. All sentinel-gated: passing the identity value
// (clearcoat=0, sheenColor=(0,0,0), …) returns zero, no GPU branch needed.
// ─────────────────────────────────────────────────────────────────────────────

// KHR_materials_clearcoat — second GGX lobe with its own roughness, fixed
// dielectric F0 = 0.04 (IOR ≈ 1.5). Layered *over* the base, with energy
// conservation taken from the clearcoat Fresnel.
math::vec3 clearcoatLobe(const math::vec3& N, const math::vec3& V, const math::vec3& L,
                         float clearcoat, float clearcoatRoughness);

// KHR_materials_sheen — Estevez & Kulla "Charlie" distribution with the
// Ashikhmin geometry term. Replicates fabric retro-reflection at grazing
// angles. Fully separable from the base specular: caller adds the result.
math::vec3 sheenLobe(const math::vec3& N, const math::vec3& V, const math::vec3& L,
                     const math::vec3& sheenColor, float sheenRoughness);

// KHR_materials_anisotropy — anisotropic GGX. Stretches the highlight along
// the tangent direction. T,B come from the surface tangent frame; rotation
// rolls the anisotropy ellipse around the surface normal.
math::vec3 anisotropicSpecular(const math::vec3& N, const math::vec3& V, const math::vec3& L,
                               const math::vec3& T, const math::vec3& B,
                               const math::vec3& F0,
                               float roughness, float anisotropy, float rotation);

// KHR_materials_iridescence — thin-film interference. Computes the optical
// path difference (OPD) for the incoming angle and modulates F0 by a
// wavelength-dependent factor. Belcour-Barla 2017 §3.
math::vec3 iridescenceFresnel(float cosTheta, float thinFilmIor,
                              float thicknessNm, const math::vec3& F0);

// KHR_materials_transmission + volume — Beer-Lambert decay through the
// medium plus refracted sample direction. Returns the transmitted
// contribution, gated by the transmission factor.
math::vec3 transmissionLobe(const math::vec3& N, const math::vec3& V,
                            const math::vec3& baseColor,
                            float transmission, float thickness,
                            float attenuationDistance,
                            const math::vec3& attenuationColor);

// ─────────────────────────────────────────────────────────────────────────────
// Single-light Cook-Torrance with KHR clearcoat + sheen + iridescence
// ─────────────────────────────────────────────────────────────────────────────
math::vec3 evaluateBRDF(const math::vec3& N, const math::vec3& Ncc, const math::vec3& V, const math::vec3& L,
                        const math::vec3& albedo, const math::vec3& F0,
                        float metallic, float roughness,
                        float ccFactor, float ccRoughness,
                        const math::vec3& sheenColor, float sheenRoughness,
                        float iridFactor, float iridIor, float iridThickness,
                        const math::vec3& T, const math::vec3& B, float anisoStr, float anisoRot);

}  // namespace mgfx::pbr
