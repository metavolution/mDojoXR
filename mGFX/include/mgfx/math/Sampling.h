#pragma once
//
// mgfx/math/Sampling.h — Hammersley low-discrepancy + importance-sampled GGX
//
// ─────────────────────────────────────────────────────────────────────────────
// MENTAL MODEL — what these functions are for
// ─────────────────────────────────────────────────────────────────────────────
//
// The IBL split-sum approximation (Karis 2013) precomputes the environment
// integral
//
//     L_o = ∫ f_r(ω_i, ω_o) · L_i(ω_i) · cos(θ_i) dω_i
//
// as the product of two simpler integrals: a *radiance* prefilter (one mip
// per roughness level) and a *BRDF* term (the 2D LUT). Both require sampling
// thousands of directions over the hemisphere. Random sampling works but
// converges noisily; we want **low-discrepancy sequences** that fill the
// hemisphere evenly with way fewer samples.
//
// Hammersley (Halton's 2D cousin) is the classic choice: cheap to compute
// (one bit-reversal per sample) and well-distributed for the Monte Carlo
// integrals we care about.
//
// Importance sampling tilts the distribution toward where the BRDF lobe is
// brightest. For GGX specular, that means sampling around the half-vector
// distribution — most of the integral's mass is in a narrow cone aligned
// with the perfect-mirror direction, so most samples should land there.
//
// We provide:
//   * hammersley2d(i, N)      — i-th of N evenly distributed points in [0,1]²
//   * importanceSampleGGX     — turn a [0,1]² point into a half-vector H
//                               distributed by D_GGX(H) · cos(θ_h)
//
// Both functions match the GLSL code we'll port to shaders/lib later, so
// the host-side IBL prefilter (CPU) and the GPU prefilter compute pass
// produce bitwise-identical results given the same inputs.
//
// ─────────────────────────────────────────────────────────────────────────────
//
// References:
//   "Real Shading in Unreal Engine 4", Brian Karis, SIGGRAPH 2013
//   "Notes on Importance Sampling", Lagarde 2012
//   "Fast Hammersley Set on the Hemisphere", Heitz 2014
//
#include <cmath>
#include <cstdint>

#include "Types.h"

namespace mgfx::math {

// Radical inverse base 2 — bit-reversal of `bits`, scaled to [0, 1).
// "Magic" constants below: hex masks for swapping bit groups of size
// 16/8/4/2/1 in a single SWAR step. The result is the bits of `bits` read
// right-to-left, scaled into a normalized fraction.
inline float radicalInverseVdC(std::uint32_t bits) {
    bits = (bits << 16u) | (bits >> 16u);
    bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
    bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
    bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
    bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
    return static_cast<float>(bits) * 2.3283064365386963e-10f;  // / 2^32
}

// Hammersley 2D point (i, N): pairs `i/N` with the radical inverse of i.
// The first axis is uniform; the second is the 1D low-discrepancy sequence.
// Together they fill [0, 1]² with no clumping or missing strips.
inline vec2 hammersley2d(std::uint32_t i, std::uint32_t N) {
    return vec2(static_cast<float>(i) / static_cast<float>(N),
                radicalInverseVdC(i));
}

// Convert a Hammersley sample into a half-vector H distributed according to
// D_GGX(H) · cos(θ_h). Caller still has to:
//   1. rotate H from local-z-up to world via the surface TBN, and
//   2. compute L = reflect(-V, H) to get the actual sample direction.
//
// roughness2 = α² where α = roughness² (we already squared once for the
// perceptual mapping). Karis 2013 §4.4 shows this remap matches what the
// runtime BRDF will see.
inline vec3 importanceSampleGGX(const vec2& xi, float roughness2) {
    const float a2 = roughness2 * roughness2;

    // Inverse CDF of D_GGX in spherical coordinates.
    const float phi      = kTwoPi * xi.x;
    const float cosTheta = std::sqrt((1.0f - xi.y) / (1.0f + (a2 - 1.0f) * xi.y));
    const float sinTheta = std::sqrt(std::max(0.0f, 1.0f - cosTheta * cosTheta));

    return vec3(sinTheta * std::cos(phi),
                sinTheta * std::sin(phi),
                cosTheta);
}

// Cosine-weighted hemisphere sampler (used for diffuse irradiance prefilter).
// Returns a direction with z-up, distributed by cos(θ_h)/π.
inline vec3 cosineSampleHemisphere(const vec2& xi) {
    const float r   = std::sqrt(xi.x);
    const float phi = kTwoPi * xi.y;
    return vec3(r * std::cos(phi), r * std::sin(phi),
                std::sqrt(std::max(0.0f, 1.0f - xi.x)));
}

}  // namespace mgfx::math
