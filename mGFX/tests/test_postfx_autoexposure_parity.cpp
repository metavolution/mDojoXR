#include "mgfx/math/Types.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>

// Default-parameter reference checks for histogram mapping and EMA adaptation.
// Variable target, gain and rate cases use the source-derived reducer fixture
// in test_exposure_reduction.cpp; this mirror is not a complete shader model.
// The GPU-only plumbing (shared-memory reduction, atomics, image I/O) is out of scope.

using mgfx::math::vec3;

// --- exposure_histogram.comp: per-texel luma + bin placement -----------------------
float aeLuma(vec3 color) {
    return glm::dot(color, vec3(0.2126f, 0.7152f, 0.0722f)); // Rec.709
}

// Returns -1 for a rejected pixel (lum <= 1e-4), else the clamped [0,255] bin index.
int aeBinIndex(vec3 color, float minLogLum, float inverseLogLumRange) {
    float lum = aeLuma(color);
    if (lum <= 0.0001f) return -1;
    float hi = minLogLum + 1.0f / inverseLogLumRange;
    float logLum = std::clamp(std::log2(lum), minLogLum, hi);
    float binFloat = (logLum - minLogLum) * inverseLogLumRange * 255.0f;
    std::uint32_t bin = static_cast<std::uint32_t>(binFloat); // GLSL uint(): trunc toward 0
    if (bin > 255u) bin = 255u;                               // GLSL clamp(uint, 0, 255)
    return static_cast<int>(bin);
}

// --- exposure_average.comp: reduction tail (invocation 0) --------------------------
float aeWeightedLogLum(float avgBin, float minLogLum, float inverseLogLumRange) {
    return (avgBin / 255.0f) / inverseLogLumRange + minLogLum;
}

float aeTargetExposure(float avgBin, float minLogLum, float inverseLogLumRange) {
    float avgLum = std::exp2(aeWeightedLogLum(avgBin, minLogLum, inverseLogLumRange));
    const float keyValue = 0.18f; // middle gray
    return keyValue / std::max(avgLum, 0.0001f);
}

float aeAdapt(float currentExposure, float targetExposure, float timeDelta) {
    const float speed = 2.0f;
    if (currentExposure <= 0.0f) return targetExposure; // cold start
    return currentExposure + (targetExposure - currentExposure) * (1.0f - std::exp(-timeDelta * speed));
}

int main() {
    const float minLog = -8.0f;
    const float invRange = 1.0f / 12.0f; // 12-stop log-luminance window; hi = +4
    const float hi = minLog + 1.0f / invRange;

    // -- luma: Rec.709 weights sum to 1 -> white=1, black=0, in-gamut stays [0,1] --
    if (std::abs(aeLuma(vec3(1.0f)) - 1.0f) > 1e-5f) return 1;
    if (std::abs(aeLuma(vec3(0.0f)) - 0.0f) > 1e-5f) return 2;
    {
        float g = aeLuma(vec3(0.25f, 0.5f, 0.75f));
        if (g < 0.0f || g > 1.0f) return 3;
    }

    // -- histogram: rejection, clamp bounds, monotonicity --
    if (aeBinIndex(vec3(0.0f), minLog, invRange) != -1) return 4;         // black rejected
    if (aeBinIndex(vec3(1e-6f), minLog, invRange) != -1) return 5;        // sub-threshold rejected
    if (aeBinIndex(vec3(1e9f), minLog, invRange) != 255) return 6;        // over-bright -> top bin
    {
        // A pixel at exactly the lower log bound lands in bin 0.
        float dim = std::exp2(minLog); // logLum == minLog
        if (aeBinIndex(vec3(dim), minLog, invRange) != 0) return 7;
        // Midpoint of the window lands mid-range and brighter never bins lower.
        float mid = std::exp2((minLog + hi) * 0.5f);
        int bMid = aeBinIndex(vec3(mid), minLog, invRange);
        if (bMid < 120 || bMid > 135) return 8;                          // ~127
        if (aeBinIndex(vec3(mid * 2.0f), minLog, invRange) < bMid) return 9; // monotonic
    }

    // -- reduction tail: bin<->logLum window round-trip --
    if (std::abs(aeWeightedLogLum(0.0f, minLog, invRange) - minLog) > 1e-4f) return 10;
    if (std::abs(aeWeightedLogLum(255.0f, minLog, invRange) - hi) > 1e-4f) return 11;

    // -- targetExposure keyed to 0.18 middle gray --
    {
        // Choose avgBin so avgLum == 0.18 exactly, then target must be ~1.0.
        float avgBin = (std::log2(0.18f) - minLog) * invRange * 255.0f;
        if (std::abs(aeTargetExposure(avgBin, minLog, invRange) - 1.0f) > 1e-4f) return 12;
    }
    {
        // avgLum below the 1e-4 floor must clamp target to 0.18/1e-4 = 1800 (finite, no inf).
        float t = aeTargetExposure(0.0f, -20.0f, invRange); // avgLum = 2^-20 << 1e-4
        if (!std::isfinite(t) || std::abs(t - 1800.0f) > 0.1f) return 13;
    }

    // -- EMA adaptation --
    if (std::abs(aeAdapt(0.0f, 5.0f, 0.016f) - 5.0f) > 1e-6f) return 14;   // cold start (exp==0)
    if (std::abs(aeAdapt(-1.0f, 5.0f, 0.016f) - 5.0f) > 1e-6f) return 15;  // cold start (exp<0)
    if (std::abs(aeAdapt(2.0f, 5.0f, 0.0f) - 2.0f) > 1e-6f) return 16;     // dt=0 -> unchanged
    if (std::abs(aeAdapt(2.0f, 5.0f, 100.0f) - 5.0f) > 1e-3f) return 17;   // large dt -> converge
    {
        float step = aeAdapt(2.0f, 5.0f, 0.5f); // partial step must sit strictly between
        if (!(step > 2.0f && step < 5.0f)) return 18;
    }

    std::cout << "test_postfx_autoexposure_parity passed\n";
    return 0;
}
