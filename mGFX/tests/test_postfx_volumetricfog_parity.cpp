#include "mgfx/math/Types.h"
#include <iostream>
#include <cmath>

// CPU mirror of shaders/volumetric_fog_accum.comp — must stay 1:1 with the GLSL.
// Pins the exponential froxel depth distribution and the front-to-back
// transmittance integration (accum.a) that composites in-scattered light.

constexpr float Z_NEAR = 0.1f;
constexpr float Z_FAR  = 100.0f;
constexpr int   GRID_Z = 64;

float fogSliceDepth(float zSlice) {
    return Z_NEAR * std::pow(Z_FAR / Z_NEAR, zSlice);
}

int main() {
    // getSliceDepth endpoints: 0 -> Z_NEAR, 1 -> Z_FAR (exponential Z slicing).
    if (std::abs(fogSliceDepth(0.0f) - Z_NEAR) > 1e-4f) return 1;
    if (std::abs(fogSliceDepth(1.0f) - Z_FAR)  > 1e-2f) return 2;

    // Slice depth is strictly increasing across the grid and matches the
    // multiplicative sliceDepthRatio recurrence in volumetric_fog_accum.comp.
    const float sliceDepthRatio = std::pow(Z_FAR / Z_NEAR, 1.0f / float(GRID_Z));
    float prevDepth = fogSliceDepth(0.0f);
    float recurDepth = Z_NEAR;
    for (int z = 1; z <= GRID_Z; ++z) {
        float d = fogSliceDepth(float(z) / float(GRID_Z));
        recurDepth *= sliceDepthRatio;
        if (!(d > prevDepth)) return 3;
        if (std::abs(d - recurDepth) > 1e-2f) return 7;
        prevDepth = d;
    }

    // Front-to-back integration with uniform positive extinction: cumulative
    // transmittance (accum.a) starts at 1.0 and strictly decreases, staying in (0,1].
    const float extinction = 0.5f; // per-froxel extinction (inject.a semantics)
    float lastDepth  = Z_NEAR;
    float alpha      = 1.0f;
    float prevAlpha  = alpha;
    for (int z = 0; z < GRID_Z; ++z) {
        float currentDepth  = lastDepth * sliceDepthRatio;
        float stepSize      = currentDepth - lastDepth;
        lastDepth           = currentDepth;
        float transmittance = std::exp(-extinction * stepSize);
        if (!(transmittance > 0.0f && transmittance <= 1.0f)) return 4;
        alpha *= transmittance;
        if (!(alpha > 0.0f && alpha < prevAlpha)) return 5;
        prevAlpha = alpha;
    }

    // Sentinel: zero extinction -> transmittance 1 -> no attenuation (no fog contributes nothing).
    if (std::abs(std::exp(-0.0f * 1.0f) - 1.0f) > 1e-6f) return 6;

    // Dense fog transmittance saturation (Slice 39): once accum.a <= 1e-4,
    // transmittance clamps to 0.0 and subsequent slices skip exp() / scattering
    // while preserving the accumulated scattered light.
    float denseLastDepth = Z_NEAR;
    float denseAlpha = 1.0f;
    float denseScattering = 0.0f;
    int saturatedAtSlice = -1;
    for (int z = 0; z < GRID_Z; ++z) {
        float currentDepth = denseLastDepth * sliceDepthRatio;
        float stepSize = currentDepth - denseLastDepth;
        denseLastDepth = currentDepth;
        if (denseAlpha <= 1e-4f) {
            denseAlpha = 0.0f;
            continue;
        }
        const float denseExtinction = 4.0f;
        const float sliceScatter = 1.5f * stepSize;
        denseScattering += sliceScatter * denseAlpha;
        denseAlpha *= std::exp(-denseExtinction * stepSize);
        if (denseAlpha <= 1e-4f) {
            denseAlpha = 0.0f;
            if (saturatedAtSlice < 0) saturatedAtSlice = z;
        }
    }
    if (saturatedAtSlice < 0 || saturatedAtSlice >= GRID_Z - 1) return 8;
    if (denseAlpha != 0.0f || !(denseScattering > 0.0f && std::isfinite(denseScattering))) return 9;

    std::cout << "test_postfx_volumetricfog_parity passed\n";
    return 0;
}
