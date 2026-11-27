// BRDF.cpp — host-side reference for the Cook-Torrance + KHR BRDF
//
// Every function here mirrors a GLSL function in shaders/lib/brdf.glsl
// (phase 1+). The parity test compares the two for matching inputs and
// flags any drift before it ships to GPU.

#include "mgfx/pbr/BRDF.h"

#include <algorithm>
#include <cmath>

#include <glm/geometric.hpp>

#include "mgfx/pbr/MaterialPack.h"  // kAttenuationDistanceInf etc.

namespace mgfx::pbr {

namespace {

// Clamp a dot product into [eps, 1] so 1/(N·V), 1/(N·L) don't blow up at
// grazing angles. Standard "fix the float singularity" trick. The exact
// epsilon doesn't matter much; mesh.frag uses 1e-4, we do too.
constexpr float kDotEpsilon = 1.0e-4f;

inline float clampDot(float d) {
    return d < kDotEpsilon ? kDotEpsilon : (d > 1.0f ? 1.0f : d);
}

}  // namespace

// ─────────────────────────────────────────────────────────────────────────────
// D — GGX / Trowbridge-Reitz
// ─────────────────────────────────────────────────────────────────────────────
float D_GGX(float NoH, float alpha) {
    const float a2  = alpha * alpha;
    const float NH2 = NoH * NoH;
    const float den = NH2 * (a2 - 1.0f) + 1.0f;
    return a2 / (math::kPi * den * den);
}

// ─────────────────────────────────────────────────────────────────────────────
// G — Smith-Schlick-GGX (separable, two G1 factors)
// ─────────────────────────────────────────────────────────────────────────────
namespace {
inline float G1_SchlickGGX(float NoX, float k) {
    return NoX / (NoX * (1.0f - k) + k);
}
}

float G_SmithGGX_Direct(float NoL, float NoV, float roughness) {
    const float r = roughness + 1.0f;
    const float k = (r * r) / 8.0f;
    return G1_SchlickGGX(clampDot(NoL), k) * G1_SchlickGGX(clampDot(NoV), k);
}

float G_SmithGGX_IBL(float NoL, float NoV, float alpha) {
    const float k = (alpha * alpha) / 2.0f;
    return G1_SchlickGGX(clampDot(NoL), k) * G1_SchlickGGX(clampDot(NoV), k);
}

// ─────────────────────────────────────────────────────────────────────────────
// F — Schlick approximation
// ─────────────────────────────────────────────────────────────────────────────
math::vec3 F_Schlick(float cosTheta, const math::vec3& F0) {
    const float t = 1.0f - clampDot(cosTheta);
    const float t5 = t * t * t * t * t;
    return F0 + (math::vec3(1.0f) - F0) * t5;
}

math::vec3 F_SchlickRoughness(float cosTheta, const math::vec3& F0, float roughness) {
    const float t = 1.0f - clampDot(cosTheta);
    const float t5 = t * t * t * t * t;
    const math::vec3 ceiling = math::vec3(std::max(1.0f - roughness, F0.x),
                                           std::max(1.0f - roughness, F0.y),
                                           std::max(1.0f - roughness, F0.z));
    return F0 + (ceiling - F0) * t5;
}

// ─────────────────────────────────────────────────────────────────────────────
// Compute F0 — dielectric/metal lerp
// ─────────────────────────────────────────────────────────────────────────────
math::vec3 computeF0(const math::vec3& baseColor,
                     float metallic,
                     float ior,
                     const math::vec3& specularColor,
                     float specularWeight) {
    // Dielectric F0 from IOR. ((1-η)/(1+η))² is the Fresnel reflectance
    // at normal incidence for a non-conducting interface. specularColor
    // and specularWeight are KHR_materials_specular's two knobs that let
    // artists tint the dielectric reflection without changing the index.
    const float r        = (1.0f - ior) / (1.0f + ior);
    const float dielF0   = r * r;
    const math::vec3 dielectric = math::vec3(dielF0) * specularColor * specularWeight;

    // Metallic F0 is just the base color: conductors reflect their
    // characteristic colour at normal incidence (gold ≈ (1.0, 0.86, 0.57)).
    const math::vec3 metal = baseColor;

    return glm::mix(dielectric, metal, metallic);
}

// ─────────────────────────────────────────────────────────────────────────────
// Specular Cook-Torrance lobe
// ─────────────────────────────────────────────────────────────────────────────
math::vec3 specularGGX(const math::vec3& N, const math::vec3& V, const math::vec3& L,
                       const math::vec3& F0, float roughness) {
    const math::vec3 H = glm::normalize(V + L);
    const float NoV = clampDot(glm::dot(N, V));
    const float NoL = clampDot(glm::dot(N, L));
    const float NoH = clampDot(glm::dot(N, H));
    const float VoH = clampDot(glm::dot(V, H));

    const float alpha = roughness * roughness;  // Burley remap

    const float        D = D_GGX(NoH, alpha);
    const float        G = G_SmithGGX_Direct(NoL, NoV, roughness);
    const math::vec3   F = F_Schlick(VoH, F0);

    return (D * G / (4.0f * NoV * NoL)) * F;
}

math::vec3 diffuseLambert(const math::vec3& albedo, const math::vec3& F, float metallic) {
    // 1 - F: energy not reflected as specular is available for diffuse.
    // (1 - metallic): metals have no diffuse lobe.
    const math::vec3 kS = F;
    const math::vec3 kD = (math::vec3(1.0f) - kS) * (1.0f - metallic);
    return kD * albedo * math::kInvPi;
}

// ─────────────────────────────────────────────────────────────────────────────
// KHR_materials_clearcoat
// ─────────────────────────────────────────────────────────────────────────────
math::vec3 clearcoatLobe(const math::vec3& N, const math::vec3& V, const math::vec3& L,
                         float clearcoat, float clearcoatRoughness) {
    if (clearcoat <= 0.0f) return math::vec3(0.0f);  // sentinel-gated

    const math::vec3 H = glm::normalize(V + L);
    const float NoV = clampDot(glm::dot(N, V));
    const float NoL = clampDot(glm::dot(N, L));
    const float NoH = clampDot(glm::dot(N, H));
    const float VoH = clampDot(glm::dot(V, H));

    const float alpha = clearcoatRoughness * clearcoatRoughness;
    const float D = D_GGX(NoH, alpha);
    const float G = G_SmithGGX_Direct(NoL, NoV, clearcoatRoughness);

    // Fixed dielectric F0 = 0.04 (IOR ≈ 1.5) per glTF KHR_clearcoat spec.
    const math::vec3 F = F_Schlick(VoH, math::vec3(0.04f));

    return clearcoat * (D * G / (4.0f * NoV * NoL)) * F;
}

// ─────────────────────────────────────────────────────────────────────────────
// KHR_materials_sheen — Estevez & Kulla "Charlie" + Ashikhmin
// ─────────────────────────────────────────────────────────────────────────────
namespace {

// Estevez-Kulla "Charlie" sheen distribution. Inverted-Gaussian feel —
// peaks at the horizon, not the half-angle, which is what fabric does.
inline float D_Charlie(float NoH, float roughness) {
    const float invR    = 1.0f / std::max(roughness, kDotEpsilon);
    const float cos2    = NoH * NoH;
    const float sin2    = 1.0f - cos2;
    return (2.0f + invR) * std::pow(sin2, 0.5f * invR) * (0.5f * math::kInvPi);
}

// Ashikhmin geometry term — separable, rough-friendly. Estevez-Kulla
// recommend it pairs cleanly with their D_Charlie above.
inline float V_Ashikhmin(float NoL, float NoV) {
    return 1.0f / (4.0f * (NoL + NoV - NoL * NoV) + kDotEpsilon);
}

}  // namespace

math::vec3 sheenLobe(const math::vec3& N, const math::vec3& V, const math::vec3& L,
                     const math::vec3& sheenColor, float sheenRoughness) {
    if (sheenColor.x + sheenColor.y + sheenColor.z <= 0.0f) {
        return math::vec3(0.0f);  // sentinel-gated by zero color
    }

    const math::vec3 H = glm::normalize(V + L);
    const float NoH = clampDot(glm::dot(N, H));
    const float NoV = clampDot(glm::dot(N, V));
    const float NoL = clampDot(glm::dot(N, L));

    const float D = D_Charlie(NoH, sheenRoughness);
    const float Vt = V_Ashikhmin(NoL, NoV);
    return sheenColor * D * Vt;
}

// ─────────────────────────────────────────────────────────────────────────────
// KHR_materials_anisotropy — anisotropic GGX (Heitz 2014)
// ─────────────────────────────────────────────────────────────────────────────
math::vec3 anisotropicSpecular(const math::vec3& N, const math::vec3& V, const math::vec3& L,
                               const math::vec3& T_in, const math::vec3& B_in,
                               const math::vec3& F0,
                               float roughness, float anisotropy, float rotation) {
    if (anisotropy <= 0.0f) return specularGGX(N, V, L, F0, roughness);

    // Roll the (T, B) frame around N by `rotation` radians.
    const float c = std::cos(rotation);
    const float s = std::sin(rotation);
    const math::vec3 T = T_in * c + B_in * s;
    const math::vec3 B = -T_in * s + B_in * c;

    // Two roughnesses: along T and along B.
    const float alpha = roughness * roughness;
    const float aT = std::max(alpha * (1.0f + anisotropy), kDotEpsilon);
    const float aB = std::max(alpha * (1.0f - anisotropy), kDotEpsilon);

    const math::vec3 H = glm::normalize(V + L);
    const float NoV = clampDot(glm::dot(N, V));
    const float NoL = clampDot(glm::dot(N, L));
    const float NoH = clampDot(glm::dot(N, H));
    const float VoH = clampDot(glm::dot(V, H));
    const float ToH = glm::dot(T, H);
    const float BoH = glm::dot(B, H);
    const float ToV = glm::dot(T, V);
    const float BoV = glm::dot(B, V);
    const float ToL = glm::dot(T, L);
    const float BoL = glm::dot(B, L);

    // D_aniso(H) = 1 / (π · aT · aB · (ToH/aT)² + (BoH/aB)² + (NoH)²)²
    const float t1 = ToH / aT;
    const float t2 = BoH / aB;
    const float denBase = t1 * t1 + t2 * t2 + NoH * NoH;
    const float D = 1.0f / (math::kPi * aT * aB * denBase * denBase + 1.0e-7f);

    // Height-correlated Smith visibility for anisotropic GGX (Heitz 2014)
    const float GGXV = NoL * glm::length(math::vec3(aT * ToV, aB * BoV, NoV));
    const float GGXL = NoV * glm::length(math::vec3(aT * ToL, aB * BoL, NoL));
    const float V_aniso = 0.5f / std::max(GGXV + GGXL, kDotEpsilon);

    const math::vec3 F = F_Schlick(VoH, F0);

    // Note: V_aniso already folds in the 1/(4*NoV*NoL) term
    return D * V_aniso * F;
}

// ─────────────────────────────────────────────────────────────────────────────
// KHR_materials_iridescence — thin-film interference (Belcour-Barla Airy)
// ─────────────────────────────────────────────────────────────────────────────
math::vec3 iridescenceFresnel(float cosTheta, float thinFilmIor,
                              float thicknessNm, const math::vec3& F0) {
    // IOR inversion per RGB: F0 = ((n-1)/(n+1))² → n = (1+√F0)/(1-√F0).
    const math::vec3 sqrtF0 = math::vec3(
        std::sqrt(std::clamp(F0.x, 0.0f, 0.9999f)),
        std::sqrt(std::clamp(F0.y, 0.0f, 0.9999f)),
        std::sqrt(std::clamp(F0.z, 0.0f, 0.9999f)));
        
    const math::vec3 n_base(
        (1.0f + sqrtF0.x) / std::max(1.0f - sqrtF0.x, kDotEpsilon),
        (1.0f + sqrtF0.y) / std::max(1.0f - sqrtF0.y, kDotEpsilon),
        (1.0f + sqrtF0.z) / std::max(1.0f - sqrtF0.z, kDotEpsilon));

    // Snell's law: air (n₀=1) → film at incidence angle cosTheta.
    const float sinThetaSq = std::max(1.0f - cosTheta * cosTheta, 0.0f) / (thinFilmIor * thinFilmIor);
    const float cosTheta2  = std::sqrt(std::max(1.0f - sinThetaSq, 0.0f));

    // Air→film amplitude reflectance
    const float r01   = (1.0f - thinFilmIor) / (1.0f + thinFilmIor);
    const float r01sq = r01 * r01;

    // Film→base amplitude per RGB channel
    const math::vec3 r12(
        (thinFilmIor - n_base.x) / (thinFilmIor + n_base.x),
        (thinFilmIor - n_base.y) / (thinFilmIor + n_base.y),
        (thinFilmIor - n_base.z) / (thinFilmIor + n_base.z));
    const math::vec3 r12sq = r12 * r12;

    // Phase Δ(λ) = 4π·n_film·d·cosθt / λ,  λ in nm.
    const float deltaBase = 4.0f * math::kPi * thinFilmIor * thicknessNm * cosTheta2;
    const math::vec3 delta(deltaBase / 660.0f, deltaBase / 550.0f, deltaBase / 440.0f);
    const math::vec3 cosD(std::cos(delta.x), std::cos(delta.y), std::cos(delta.z));

    // Airy 2-interface formula
    const math::vec3 num(
        r01sq + r12sq.x + 2.0f * r01 * r12.x * cosD.x,
        r01sq + r12sq.y + 2.0f * r01 * r12.y * cosD.y,
        r01sq + r12sq.z + 2.0f * r01 * r12.z * cosD.z);
        
    const math::vec3 denom(
        1.0f + r01sq * r12sq.x + 2.0f * r01 * r12.x * cosD.x,
        1.0f + r01sq * r12sq.y + 2.0f * r01 * r12.y * cosD.y,
        1.0f + r01sq * r12sq.z + 2.0f * r01 * r12.z * cosD.z);

    return math::vec3(
        std::clamp(num.x / std::max(denom.x, kDotEpsilon), 0.0f, 1.0f),
        std::clamp(num.y / std::max(denom.y, kDotEpsilon), 0.0f, 1.0f),
        std::clamp(num.z / std::max(denom.z, kDotEpsilon), 0.0f, 1.0f));
}

// ─────────────────────────────────────────────────────────────────────────────
// KHR_materials_transmission + volume — Beer-Lambert
// ─────────────────────────────────────────────────────────────────────────────
math::vec3 transmissionLobe(const math::vec3& N, const math::vec3& V,
                            const math::vec3& baseColor,
                            float transmission, float thickness,
                            float attenuationDistance,
                            const math::vec3& attenuationColor) {
    if (transmission <= 0.0f) return math::vec3(0.0f);  // sentinel-gated

    // Beer-Lambert: T(d) = attenuationColor^(d / attenuationDistance)
    // where d is the optical path through the volume.
    // For thin transmission (no volume) thickness ≈ 0 and we just tint
    // by baseColor; for true volume we'd ray-march.
    const float d = std::max(thickness, 0.0f);
    math::vec3 attenuation(1.0f);
    if (attenuationDistance < kAttenuationDistanceInf && attenuationDistance > kDotEpsilon) {
        // exp(ln(c) · d/dist) per channel = pow(c, d/dist)
        const float exponent = d / attenuationDistance;
        attenuation = math::vec3(std::pow(std::max(attenuationColor.x, kDotEpsilon), exponent),
                                 std::pow(std::max(attenuationColor.y, kDotEpsilon), exponent),
                                 std::pow(std::max(attenuationColor.z, kDotEpsilon), exponent));
    }
    return transmission * baseColor * attenuation;
}



// ─────────────────────────────────────────────────────────────────────────────
// Single-light Cook-Torrance with KHR clearcoat + sheen + iridescence
// ─────────────────────────────────────────────────────────────────────────────
namespace {
inline math::vec3 brdfSafeNormalize(const math::vec3& v, const math::vec3& fallback) {
    if (std::isnan(v.x) || std::isnan(v.y) || std::isnan(v.z) ||
        std::isinf(v.x) || std::isinf(v.y) || std::isinf(v.z)) return fallback;
    const float len2 = glm::dot(v, v);
    return (len2 > kDotEpsilon * kDotEpsilon) ? v * (1.0f / std::sqrt(len2)) : fallback;
}

// Karis 2013 LUT-free split-sum fit — MUST match brdf.glsl envBRDFTerms_LutFree
// exactly so host and shader agree per channel. Returns the (A, B) scale/bias;
// single-scatter is F0·A + B, and directional albedo Ess = A + B.
[[maybe_unused]] inline math::vec2 envBRDFTerms_LutFree(float NoV, float roughness) {
    const math::vec4 c0(-1.0f, -0.0275f, -0.572f,  0.022f);
    const math::vec4 c1( 1.0f,  0.0425f,  1.040f, -0.040f);
    const math::vec4 r = roughness * c0 + c1;
    const float a004 = std::min(r.x * r.x, std::exp2(-9.28f * NoV)) * r.x + r.y;
    return math::vec2(-1.04f, 1.04f) * a004 + math::vec2(r.z, r.w);
}
} // namespace

math::vec3 evaluateBRDF(const math::vec3& N, const math::vec3& Ncc, const math::vec3& V, const math::vec3& L,
                        const math::vec3& albedo, const math::vec3& F0,
                        float metallic, float roughness,
                        float ccFactor, float ccRoughness,
                        const math::vec3& sheenColor, float sheenRoughness,
                        float iridFactor, float iridIor, float iridThickness,
                        const math::vec3& T, const math::vec3& B, float anisoStr, float anisoRot) {
    math::vec3 H = brdfSafeNormalize(L + V, N);
    float NoV = clampDot(glm::dot(N, V));
    float NoL = clampDot(glm::dot(N, L));
    float NoH = clampDot(glm::dot(N, H));
    float VoH = clampDot(glm::dot(V, H));

    float alpha = roughness * roughness;
    float D = D_GGX(NoH, alpha);
    
    // V_SmithGGXCorrelated
    float a2 = alpha * alpha;
    float ggxV = NoL * std::sqrt(NoV * NoV * (1.0f - a2) + a2);
    float ggxL = NoV * std::sqrt(NoL * NoL * (1.0f - a2) + a2);
    float Vis = 0.5f / std::max(ggxV + ggxL, kDotEpsilon);

    if (anisoStr > 0.0f) {
        float cosA = std::cos(anisoRot);
        float sinA = std::sin(anisoRot);
        math::vec3 Ta = brdfSafeNormalize(cosA * T + sinA * B, T);
        math::vec3 Ba = brdfSafeNormalize(glm::cross(N, Ta), B);
        float at = std::max(alpha * (1.0f + anisoStr), kDotEpsilon);
        float ab = std::max(alpha * (1.0f - anisoStr), kDotEpsilon);
        float ToH = glm::dot(Ta, H);  float BoH = glm::dot(Ba, H);
        float ToV = glm::dot(Ta, V);  float BoV = glm::dot(Ba, V);
        float ToL = glm::dot(Ta, L);  float BoL = glm::dot(Ba, L);
        
        // D_GGX_aniso
        float f = ToH * ToH / (at * at) + BoH * BoH / (ab * ab) + NoH * NoH;
        D = 1.0f / (math::kPi * at * ab * f * f);
        
        // V_GGX_aniso
        float GGXV = NoL * glm::length(math::vec3(at * ToV, ab * BoV, NoV));
        float GGXL = NoV * glm::length(math::vec3(at * ToL, ab * BoL, NoL));
        Vis = 0.5f / std::max(GGXV + GGXL, kDotEpsilon);
    }

    math::vec3 F_base = F_Schlick(VoH, F0);
    math::vec3 F = (iridFactor > 0.0f)
                       ? glm::mix(F_base, iridescenceFresnel(VoH, iridIor, iridThickness, F0), iridFactor)
                       : F_base;

    math::vec3 specular = D * Vis * F;

    // Multi-scatter energy compensation (Kulla-Conty / Fdez-Aguera) — mirror of
    // brdf.glsl. Re-add the inter-microfacet bounces single-scatter Cook-Torrance
    // drops, so rough metals don't darken; weighted by F0 (metals lose most).
    {
        // A+B cancels the split-sum fit's +/-1.04*a004 terms. Retain
        // r.z+r.w and the original clamp, matching brdf.glsl; floating-point
        // rounding can differ slightly from adding separately evaluated A/B.
        const float rz = roughness * -0.572f + 1.040f;
        const float rw = roughness *  0.022f - 0.040f;
        const float Ess = std::clamp(rz + rw, kDotEpsilon, 1.0f);
        specular *= math::vec3(1.0f) + F0 * (1.0f / Ess - 1.0f);
    }

    math::vec3 kd = (math::vec3(1.0f) - F) * (1.0f - metallic);
    math::vec3 diffuse = kd * albedo * math::kInvPi;

    math::vec3 lobe = diffuse + specular;

    if (ccFactor > 0.0f) {
        float ccNoV = clampDot(glm::dot(Ncc, V));
        float ccNoL = clampDot(glm::dot(Ncc, L));
        float ccNoH = clampDot(glm::dot(Ncc, H));
        float cc_alpha = ccRoughness * ccRoughness;
        float ccD = D_GGX(ccNoH, std::max(cc_alpha, kDotEpsilon));
        
        float cc_a2 = cc_alpha * cc_alpha;
        float cc_ggxV = ccNoL * std::sqrt(ccNoV * ccNoV * (1.0f - cc_a2) + cc_a2);
        float cc_ggxL = ccNoV * std::sqrt(ccNoL * ccNoL * (1.0f - cc_a2) + cc_a2);
        float ccV = 0.5f / std::max(cc_ggxV + cc_ggxL, kDotEpsilon);
        
        float ccF = F_Schlick(VoH, math::vec3(0.04f)).x;
        float ccLobe = ccD * ccV * ccF * ccFactor;
        float ccF_view = F_Schlick(ccNoV, math::vec3(0.04f)).x;
        lobe = lobe * (1.0f - ccF_view * ccFactor) + math::vec3(ccLobe);
    }

    if (std::max({sheenColor.x, sheenColor.y, sheenColor.z}) > 0.0f) {
        float sR = std::max(sheenRoughness, kDotEpsilon);
        float invR = 1.0f / std::max(sR * sR, kDotEpsilon);
        float h = clampDot(NoH);
        float sin2 = std::max(1.0f - h * h, 0.0f);
        float sD = (2.0f + invR) * std::pow(sin2, invR * 0.5f) * (0.5f * math::kInvPi);
        
        float sV = 1.0f / std::max(4.0f * (NoL + NoV - NoL * NoV), kDotEpsilon);
        math::vec3 sheenLobe_val = sheenColor * sD * sV;
        float sheenScale = std::max({sheenColor.x, sheenColor.y, sheenColor.z});
        lobe = lobe * (1.0f - sheenScale) + sheenLobe_val;
    }

    return lobe * NoL;
}
}  // namespace mgfx::pbr
