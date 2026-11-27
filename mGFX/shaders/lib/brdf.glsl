// shaders/lib/brdf.glsl — Cook-Torrance BRDF kernel for the mGFX PBR pipeline.
//
// Contains: isotropic GGX (D/V/F), anisotropic GGX (Burley/Heitz),
// sheen (Charlie NDF + Ashikhmin visibility), KHR iridescence thin-film
// Airy Fresnel, and the LUT-free split-sum IBL fit (Karis 2013 /
// Fdez-Aguera 2019). The top-level `evaluateBRDF` wires all lobes with
// KHR-spec layering: base → iridescence → clearcoat → sheen.
//
// MIRROR — mirrors mgfx::pbr::BRDF (include/mgfx/pbr/BRDF.h). Any change
// to the microfacet math must be made in both places so that host-side
// importance sampling (IBL bake) and GPU shading agree per channel.
//
// SCOPE — forward-shading, per-fragment, per-light evaluation. No uniforms,
// no samplers, no UBO bindings. Every input is a function argument so this
// file can be included by any shader (mesh, decal, hair, sky) without
// descriptor-set conflicts.
//
// DEPENDENCIES — requires M_PI and EPS to be visible at call sites.
// This file guards both with #ifndef so including it after a shader that
// already defines them is safe; if neither is defined the fallback values
// below are injected exactly once.
//
// USAGE
//   #include "lib/brdf.glsl"
// The glslc -I flag wired in CMakeLists.txt for lib/atmosphere.glsl covers
// this file automatically.

#ifndef MGFX_SHADERS_LIB_BRDF_GLSL
#define MGFX_SHADERS_LIB_BRDF_GLSL

#ifndef M_PI
#define M_PI 3.14159265359
#endif

#ifndef EPS
#define EPS 1e-4
#endif

vec3 brdfSafeNormalize(vec3 v, vec3 fallback) {
    if (any(isnan(v)) || any(isinf(v))) return fallback;
    float len2 = dot(v, v);
    return (len2 > EPS * EPS) ? v * inversesqrt(len2) : fallback;
}

float brdfClampDot(float d) {
    return clamp(d, EPS, 1.0);
}

// ─── Isotropic GGX — Trowbridge-Reitz NDF ─────────────────────────────────
// Roughness is stored as perceptual roughness; callers pass alpha = rough².
// The (NoH² (a²-1) + 1)² denominator is the Lagarde / Epic form that avoids
// a separate π normalisation step.
float D_GGX(float NoH, float alpha) {
    float a2 = alpha * alpha;
    float f  = NoH * NoH * (a2 - 1.0) + 1.0;
    return a2 / (M_PI * f * f);
}

// Schlick 1994 Fresnel approximation — (1-x)^5 via repeated squaring so no
// transcendental is needed. Exact on [0,1]; ~2× faster than pow() on most
// GPU microarchitectures.
vec3 F_Schlick(float cosTheta, vec3 F0) {
    float k  = 1.0 - brdfClampDot(cosTheta);
    float k2 = k * k;
    return F0 + (1.0 - F0) * (k2 * k2 * k);
}

// Karis 2013 split-sum analytic BRDF response (UE4 "Real Shading in UE4",
// SIGGRAPH 2013, EnvBRDFApprox). Returns the bare scale/bias vec2(A, B)
// — within ~1% of a baked split-sum BRDF LUT over (NoV, roughness) ∈ [0,1]².
//
// Exposed as vec2 (not the F0-weighted scalar) because two consumers share
// the same call: (a) envBRDF_LutFree returns F0·A + B (single-scatter), and
// (b) the Fdez-Aguera 2019 multi-scatter path reads Ess = A + B to derive
// the missing-energy term Ems = 1 - Ess. One call drives both — no re-eval.
vec2 envBRDFTerms_LutFree(float NoV, float roughness) {
#if defined(MGFX_MESH_DIRECT_OUTPUT) && MGFX_MESH_DIRECT_OUTPUT
    const mediump vec4 c0 = vec4(-1.0, -0.0275, -0.572,  0.022);
    const mediump vec4 c1 = vec4( 1.0,  0.0425,  1.040, -0.040);
    mediump vec4 r = roughness * c0 + c1;
    mediump float invNoV = 1.0 - clamp(NoV, 0.0, 1.0);
    mediump float invNoV2 = invNoV * invNoV;
    mediump float expApprox = invNoV2 * invNoV2 * invNoV2;
    mediump float a004 = min(r.x * r.x, expApprox) * r.x + r.y;
    return vec2(-1.04, 1.04) * a004 + r.zw;
#else
    const vec4 c0 = vec4(-1.0, -0.0275, -0.572,  0.022);
    const vec4 c1 = vec4( 1.0,  0.0425,  1.040, -0.040);
    vec4 r = roughness * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * NoV)) * r.x + r.y;
    return vec2(-1.04, 1.04) * a004 + r.zw;
#endif
}

// Single-scatter IBL specular factor: ambSpec = envRadiance × result.
vec3 envBRDF_LutFree(float NoV, float roughness, vec3 F0) {
    vec2 AB = envBRDFTerms_LutFree(NoV, roughness);
    return F0 * AB.x + AB.y;
}

// Height-correlated Smith visibility with precomputed view-dependent term
// `ggxV_term = sqrt(NoV * NoV * (1.0 - a2) + a2)`. Eliminates redundant
// `sqrt` evaluations when shading multiple lights at a single fragment.
float V_SmithGGXCorrelatedWithViewTerm(float NoV, float NoL, float a2, float ggxV_term) {
    float ggxV = NoL * ggxV_term;
    float ggxL = NoV * sqrt(NoL * NoL * (1.0 - a2) + a2);
    return 0.5 / max(ggxV + ggxL, EPS);
}

// Height-correlated Smith visibility (Heitz 2014). The 1/(4·NoV·NoL)
// Cook-Torrance denominator is already folded in — callers just multiply.
float V_SmithGGXCorrelated(float NoV, float NoL, float alpha) {
    float a2 = alpha * alpha;
    float ggxV_term = sqrt(NoV * NoV * (1.0 - a2) + a2);
    return V_SmithGGXCorrelatedWithViewTerm(NoV, NoL, a2, ggxV_term);
}

// ─── KHR_materials_anisotropy — anisotropic GGX (Burley 2012 / Heitz 2014) ─
//
// `at` and `ab` are GGX alpha values along tangent and bitangent axes
// (same scale as alpha = roughness² in D_GGX). When at == ab == alpha
// (anisoStrength = 0) this reduces to D_GGX exactly:
//
//   f = (ToH² + BoH²)/α² + NoH²  =  (1 − NoH²)/α² + NoH²
//     = (1 + NoH²·(α²−1)) / α²
//   D = α⁴ / (π·α²·(1 + NoH²·(α²−1))²)  =  α² / (π·f_iso²)  ≡ D_GGX
//
// P1 sentinel: at anisoStrength = 0, evaluateBRDF skips both functions via
// an `if (anisoStr > 0.0)` guard — zero aniso cost at the common case.
float D_GGX_aniso(float NoH, float ToH, float BoH, float at, float ab) {
    float f = ToH * ToH / (at * at) + BoH * BoH / (ab * ab) + NoH * NoH;
    return 1.0 / (M_PI * at * ab * f * f);
}

// Height-correlated Smith visibility for anisotropic GGX (Heitz 2014 §3.3).
// Substituting the anisotropic Lambda into the correlated G2 formula yields
// the length-vector form. At anisoStrength = 0 (at = ab = alpha) this
// reduces to V_SmithGGXCorrelated numerically, confirming the bypass holds
// even without the `if` guard (the guard avoids 6 extra dots + sin/cos).
float V_GGX_aniso(float NoV, float NoL,
                   float ToV, float BoV, float ToL, float BoL,
                   float at, float ab) {
    float GGXV = NoL * length(vec3(at * ToV, ab * BoV, NoV));
    float GGXL = NoV * length(vec3(at * ToL, ab * BoL, NoL));
    return 0.5 / max(GGXV + GGXL, EPS);
}

// ─── KHR_materials_sheen — fabric micro-fibre sheen ───────────────────────
// Estevez-Kulla 2017 Charlie NDF for the sheen lobe.
float D_Charlie(float NoH, float r) {
    float r2   = r * r;
    float invR = 1.0 / max(r2, EPS);
    float h    = brdfClampDot(NoH);
    float cos2 = h * h;
    float sin2 = max(1.0 - cos2, 0.0);
    return (2.0 + invR) * pow(sin2, invR * 0.5) / (2.0 * M_PI);
}

// Ashikhmin 2000 visibility for the sheen lobe — cheap and well-behaved at
// grazing angles where Charlie NDF peaks.
float V_Ashikhmin(float NoL, float NoV) {
    return 1.0 / max(4.0 * (NoL + NoV - NoL * NoV), EPS);
}

// Compute F0 for a dielectric/metallic surface respecting KHR_materials_ior
// and KHR_materials_specular. For metals (metallic=1) F0 == albedo (coloured
// Fresnel). For dielectrics, IOR → Fresnel via Fresnel's formula at normal
// incidence; specular colour + weight scale the dielectric base.
vec3 computeF0(vec3 albedo, float metallic, float ior,
                vec3 specColor, float specWeight) {
    float k = (1.0 - ior) / (1.0 + ior);
    float f0_diel = k * k;
    vec3 dielectric = vec3(f0_diel) * specColor * specWeight;
    return mix(dielectric, albedo, metallic);
}

// ─── KHR_materials_iridescence — thin-film Airy interference Fresnel ──────
//
// A dielectric film (IOR n_film, thickness d nm) sits over the base surface.
// Reflections at the two interfaces (air→film, film→base) accumulate an
// optical path difference OPD = 2·n_film·d·cosθt, giving a per-wavelength
// phase shift Δ = 2π·OPD/λ. The exact 2-interface Airy sum:
//
//   R(λ) = (r₀₁² + r₁₂² + 2·r₀₁·r₁₂·cos Δ) /
//           (1   + r₀₁²·r₁₂² + 2·r₀₁·r₁₂·cos Δ)
//
// where  r₀₁ = (1−n_film)/(1+n_film)    — amplitude at air→film
//        r₁₂ = per-channel, from baseF0 via IOR inversion:
//              n_base(λ) = (1+√F0(λ)) / (1−√F0(λ))
//
// For metals, coloured F0 propagates the metal tint through the Airy phase.
// For dielectrics, per-channel phase differences produce rainbow hue rotation.
//
// P1 sentinel: iridFactor=0 → evaluateBRDF blends this result away with
// weight 0 (mix). evalIridescence still runs but the result is discarded
// with no warp divergence — same cost for all fragments in the batch.
//
// References: Belcour & Barla 2017 (ACM TOG §3); KHR_materials_iridescence
//             spec §4 (wavelength primaries R=660nm G=550nm B=440nm).
vec3 evalIridescence(float cosVH, float n_film, float thickness_nm, vec3 baseF0) {
    // IOR inversion per RGB: F0 = ((n-1)/(n+1))² → n = (1+√F0)/(1-√F0).
    // Clamp below 0.9999 to keep n_base finite at metallic F0=1.
    vec3 sqrtF0  = sqrt(clamp(baseF0, vec3(0.0), vec3(0.9999)));
    vec3 n_base  = (vec3(1.0) + sqrtF0) / max(vec3(1.0) - sqrtF0, vec3(EPS));

    // Snell's law: air (n₀=1) → film at half-vector incidence angle cosVH.
    float sinThetaSq = max(1.0 - cosVH * cosVH, 0.0) / (n_film * n_film);
    float cosTheta2  = sqrt(max(1.0 - sinThetaSq, 0.0));

    // Air→film amplitude reflectance (scalar — film IOR not wavelength-dependent).
    float r01   = (1.0 - n_film) / (1.0 + n_film);
    float r01sq = r01 * r01;

    // Film→base amplitude per RGB channel (coloured base propagates metal tint).
    vec3 r12   = (vec3(n_film) - n_base) / (vec3(n_film) + n_base);
    vec3 r12sq = r12 * r12;

    // Phase Δ(λ) = 4π·n_film·d·cosθt / λ,  λ in nm.
    // Belcour primaries: R=660nm G=550nm B=440nm.
    vec3 delta = (4.0 * M_PI * n_film * thickness_nm * cosTheta2)
                 / vec3(660.0, 550.0, 440.0);
    vec3 cosD = cos(delta);

    // Airy 2-interface formula — vectorised over RGB.
    vec3 num   = vec3(r01sq) + r12sq + 2.0 * r01 * r12 * cosD;
    vec3 denom = vec3(1.0)   + r01sq * r12sq + 2.0 * r01 * r12 * cosD;
    return clamp(num / max(denom, vec3(EPS)), vec3(0.0), vec3(1.0));
}

// Isotropic single-lobe Cook-Torrance + energy-conserving diffuse with precomputed
// view terms. Uses dual-rate mediump (FP16) ALU on DirectForward Stage-1 where
// roughness >= 0.24 guarantees alpha^2 >= 3.31e-3 (well above FP16 subnormal range).
vec3 evaluateIsotropicCoreBRDFWithViewTerms(vec3 N, vec3 V, vec3 L,
                                            vec3 albedo, vec3 F0, float metallic,
                                            float rawNoV, float NoV,
                                            float alpha, float a2, float ggxV_term,
                                            vec3 msEnergyScale) {
#if defined(MGFX_MESH_DIRECT_OUTPUT) && MGFX_MESH_DIRECT_OUTPUT
    const mediump float rawNoL = dot(N, L);
    if (rawNoV <= EPS || rawNoL <= EPS) return vec3(0.0);

    mediump vec3  hRaw = L + V;
    mediump float hLen2 = dot(hRaw, hRaw);
    mediump vec3  H   = (hLen2 > 1e-6) ? (hRaw * inversesqrt(hLen2)) : N;
    mediump float NoL = clamp(rawNoL, 1e-4, 1.0);
    mediump float NoH = clamp(dot(N, H), 1e-4, 1.0);
    mediump float VoH = clamp(dot(V, H), 1e-4, 1.0);

    mediump float safeA2 = max(a2, 1e-4);
    mediump float denom = NoH * NoH * (safeA2 - 1.0) + 1.0;
    mediump float D     = min(safeA2 / max(M_PI * denom * denom, 1e-4), 2048.0);
    mediump float ggxL  = NoV * sqrt(NoL * NoL * (1.0 - safeA2) + safeA2);
    mediump float Vis   = 0.5 / max(NoL * ggxV_term + ggxL, 1e-4);
    mediump float omVoH = 1.0 - VoH;
    mediump float omVoH2 = omVoH * omVoH;
    mediump vec3  F     = F0 + (vec3(1.0) - F0) * (omVoH2 * omVoH2 * omVoH);

    mediump vec3 specular = (D * Vis * F) * msEnergyScale;
    mediump vec3 diffuse  = ((vec3(1.0) - F) * (1.0 - metallic)) * (albedo * (1.0 / M_PI));
    return (diffuse + specular) * NoL;
#else
    const float rawNoL = dot(N, L);
    if (rawNoV <= EPS || rawNoL <= EPS) return vec3(0.0);

    vec3  H   = brdfSafeNormalize(L + V, N);
    float NoL = brdfClampDot(rawNoL);
    float NoH = brdfClampDot(dot(N, H));
    float VoH = brdfClampDot(dot(V, H));

    float D   = min(D_GGX(NoH, alpha), 2048.0);
    float Vis = V_SmithGGXCorrelatedWithViewTerm(NoV, NoL, a2, ggxV_term);
    vec3  F   = F_Schlick(VoH, F0);

    vec3 specular = (D * Vis * F) * msEnergyScale;
    vec3 diffuse  = ((vec3(1.0) - F) * (1.0 - metallic)) * (albedo * (1.0 / M_PI));
    return (diffuse + specular) * NoL;
#endif
}

// ─── Single-light Cook-Torrance with precomputed view-invariant terms ──────
//
// Hoisting `rawNoV`, `NoV`, `alpha`, `a2`, `ggxV_term`, and `msEnergyScale`
// out of the per-light invocation eliminates duplicate dot(N, V), Smith-GGX
// view square-root, and Kulla-Conty `exp2(-9.28 * NoV)` multi-scatter polynomial
// evaluations when shading multiple directional/fill/punctual lights per pixel.
vec3 evaluateBRDFWithViewTerms(vec3 N, vec3 Ncc, vec3 V, vec3 L,
                               vec3 albedo, vec3 F0,
                               float metallic,
                               float rawNoV, float NoV,
                               float alpha, float a2, float ggxV_term,
                               vec3 msEnergyScale,
                               float ccFactor, float ccRoughness,
                               vec3  sheenColor, float sheenRoughness,
                               float iridFactor, float iridIor, float iridThickness,
                               vec3 T, vec3 B, float anisoStr, float anisoRot) {
    // A forward renderer must reject a light behind the surface before the
    // microfacet division.  Clamping a negative N·L up to EPS creates an
    // artificial, extremely narrow grazing lobe; at pixel resolution those
    // lobes present as salt-and-pepper fireflies rather than illumination.
    const float rawNoL = dot(N, L);
    if (rawNoV <= EPS || rawNoL <= EPS) return vec3(0.0);

    vec3  H   = brdfSafeNormalize(L + V, N);
    float NoL = brdfClampDot(rawNoL);
    float NoH = brdfClampDot(dot(N, H));
    float VoH = brdfClampDot(dot(V, H));

    // The analytical GGX peak is unbounded as roughness tends to zero.  A
    // small display-space ceiling prevents sub-pixel highlights from turning
    // into temporal fireflies while retaining a bright polished response.
    float D     = min(D_GGX(NoH, alpha), 2048.0);
    float Vis   = V_SmithGGXCorrelatedWithViewTerm(NoV, NoL, a2, ggxV_term);

    // KHR_materials_anisotropy: override D and Vis with anisotropic variants
    // when anisoStrength > 0. T/B are rotated by anisoRotation (radians) in
    // the tangent plane to set the highlight-streak direction.
    //   αT = α·(1+s) — wider lobe along tangent  (brush direction)
    //   αB = α·(1-s) — narrower lobe along bitangent
    // Rotation via normalize(cross(N, Ta)) guarantees Ba ⊥ N even when
    // normal-map perturbation drifts T and B apart during interpolation.
    // Matches the Khronos KHR_materials_anisotropy reference shader exactly.
#if !MGFX_MESH_CORE_MATERIAL
    if (anisoStr > 0.0) {
        float cosA = cos(anisoRot);
        float sinA = sin(anisoRot);
        vec3 Ta = brdfSafeNormalize(cosA * T + sinA * B, T);
        vec3 Ba = brdfSafeNormalize(cross(N, Ta), B);
        float at = max(alpha * (1.0 + anisoStr), EPS);
        float ab = max(alpha * (1.0 - anisoStr), EPS);
        float ToH = dot(Ta, H);  float BoH = dot(Ba, H);
        float ToV = dot(Ta, V);  float BoV = dot(Ba, V);
        float ToL = dot(Ta, L);  float BoL = dot(Ba, L);
        D   = min(D_GGX_aniso(NoH, ToH, BoH, at, ab), 2048.0);
        Vis = V_GGX_aniso(NoV, NoL, ToV, BoV, ToL, BoL, at, ab);
    }
#endif

    // KHR_materials_iridescence is absent from the Core-PBR family.
    vec3 F      = F_Schlick(VoH, F0);
#if !MGFX_MESH_CORE_MATERIAL
    if (iridFactor > 0.0) {
        F = mix(F, evalIridescence(VoH, iridIor, iridThickness, F0), iridFactor);
    }
#endif

    vec3 specular = (D * Vis * F) * msEnergyScale;

    // Energy-conserving diffuse: kd = (1-F)(1-metallic).
    vec3 kd      = (vec3(1.0) - F) * (1.0 - metallic);
    vec3 diffuse = kd * albedo / M_PI;

    vec3 lobe = diffuse + specular;

#if !MGFX_MESH_CORE_MATERIAL
    // KHR_materials_clearcoat: fixed dielectric F0=0.04, separate normal.
    // Re-evaluating dot products against Ncc lets the clearcoat microfacet
    // distribution respond to its own normal map. When Ncc==N (neutral stub)
    // all values reduce to the base layer's — bit-identical bypass.
    if (ccFactor > 0.0) {
        float ccNoV = brdfClampDot(dot(Ncc, V));
        float ccNoL = brdfClampDot(dot(Ncc, L));
        float ccNoH = brdfClampDot(dot(Ncc, H));
        float cc_alpha = ccRoughness * ccRoughness;
        float ccD      = D_GGX(ccNoH, max(cc_alpha, EPS));
        float ccV      = V_SmithGGXCorrelated(ccNoV, ccNoL, max(cc_alpha, EPS));
        float ccF      = F_Schlick(VoH, vec3(0.04)).x;
        float ccLobe   = ccD * ccV * ccF * ccFactor;
        // View-dependent clearcoat Fresnel uses the clearcoat normal — the
        // coat reflects from its own surface, not the base orientation.
        float ccF_view = F_Schlick(ccNoV, vec3(0.04)).x;
        lobe = lobe * (1.0 - ccF_view * ccFactor) + vec3(ccLobe);
    }

    // KHR_materials_sheen: Charlie NDF + Ashikhmin visibility on top.
    // Sheen energy conservation: attenuate base by max channel (sheenScale).
    if (max(max(sheenColor.r, sheenColor.g), sheenColor.b) > 0.0) {
        float sD = D_Charlie(NoH, max(sheenRoughness, EPS));
        float sV = V_Ashikhmin(NoL, NoV);
        vec3  sheenLobe  = sheenColor * sD * sV;
        float sheenScale = max(max(sheenColor.r, sheenColor.g), sheenColor.b);
        lobe = lobe * (1.0 - sheenScale) + sheenLobe;
    }

#endif

    return lobe * NoL;
}

// ─── Single-light Cook-Torrance with KHR clearcoat + sheen + iridescence ──
//
// `N`   = base-layer perturbed normal (from normalSampler, TBN space).
// `Ncc` = clearcoat-layer perturbed normal (from clearcoatNormalSampler).
//         When the slot holds the neutral stub, Ncc == N and clearcoat dot
//         products collapse to the pre-slice values — bit-identical bypass.
//
// Layering order (KHR spec §3.5):
//   1. Base lobe (diffuse + specular + iridescence Fresnel blend).
//   2. Clearcoat attenuation: base *= (1 - ccF_view·ccFactor).
//   3. Sheen on top: lobe *= (1 - sheenMax) + sheenLobe.
//
// P1 sentinel discipline:
//   anisoStr = 0  → aniso block skipped entirely (if guard).
//   iridFactor = 0 → mix weight 0 discards evalIridescence output.
//   ccFactor = 0  → clearcoat block skipped (if guard).
//   sheenColor = 0 → sheen block skipped (max-channel guard).
vec3 evaluateBRDF(vec3 N, vec3 Ncc, vec3 V, vec3 L,
                   vec3 albedo, vec3 F0,
                   float metallic, float roughness,
                   float ccFactor, float ccRoughness,
                   vec3  sheenColor, float sheenRoughness,
                   float iridFactor, float iridIor, float iridThickness,
                   vec3 T, vec3 B, float anisoStr, float anisoRot) {
    const float rawNoV = dot(N, V);
    const float NoV    = brdfClampDot(rawNoV);
    const float alpha  = roughness * roughness;
    const float a2     = alpha * alpha;
    const float ggxV_term = sqrt(NoV * NoV * (1.0 - a2) + a2);
    // Multi-scatter energy compensation (Kulla-Conty 2017 / Fdez-Aguera 2019).
    // The +/-1.04*a004 terms cancel in A+B. The two remaining
    // components retain the fit coefficients; floating-point rounding
    // can differ slightly from adding the separately evaluated A and B.
    float rz = roughness * -0.572 + 1.040;
    float rw = roughness *  0.022 - 0.040;
    float Ess  = clamp(rz + rw, EPS, 1.0);
    vec3  msEnergyScale = vec3(1.0) + F0 * (1.0 / Ess - 1.0);
    return evaluateBRDFWithViewTerms(
        N, Ncc, V, L, albedo, F0, metallic,
        rawNoV, NoV, alpha, a2, ggxV_term, msEnergyScale,
        ccFactor, ccRoughness, sheenColor, sheenRoughness,
        iridFactor, iridIor, iridThickness, T, B, anisoStr, anisoRot);
}

#endif  // MGFX_SHADERS_LIB_BRDF_GLSL
