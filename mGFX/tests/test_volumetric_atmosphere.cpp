#include "SculptureAtmosphereEngine.h"
#include "SculptureVolumetricAtmosphere.h"

#include <cmath>
#include <cstdio>
#include <vector>
#include <algorithm>

namespace {

int fail(const char* message) {
    std::fprintf(stderr, "[AtmosphereEngine] FAIL: %s\n", message);
    return 1;
}

} // namespace

int main() {
    using namespace epi_sculpt;

    // -------------------------------------------------------------------------
    // Test 1: Phase Function Energy Conservation (Integrals == 1.0)
    // -------------------------------------------------------------------------
    {
        constexpr float kPi = 3.14159265358979323846f;
        constexpr int kSamples = 1000;
        constexpr float dCos = 2.0f / static_cast<float>(kSamples);

        // Henyey-Greenstein Normalization: \int_{-1}^1 2\pi \Phi_{HG}(\mu, g) d\mu == 1.0
        const float gValues[] = {-0.6f, 0.0f, 0.45f, 0.8f};
        for (float g : gValues) {
            float integral = 0.0f;
            for (int i = 0; i < kSamples; ++i) {
                float cosTheta = -1.0f + (static_cast<float>(i) + 0.5f) * dCos;
                float val = SculptureAtmosphereEngine::evaluateHenyeyGreenstein(cosTheta, g);
                integral += 2.0f * kPi * val * dCos;
            }
            if (std::abs(integral - 1.0f) > 0.015f) {
                std::fprintf(stderr, "HG integral for g=%f is %f\n", g, integral);
                return fail("Henyey-Greenstein phase function failed energy conservation");
            }
        }

        // Rayleigh Normalization: \int_{-1}^1 2\pi \Phi_R(\mu) d\mu == 1.0
        float rayleighIntegral = 0.0f;
        for (int i = 0; i < kSamples; ++i) {
            float cosTheta = -1.0f + (static_cast<float>(i) + 0.5f) * dCos;
            float val = SculptureAtmosphereEngine::evaluateRayleigh(cosTheta);
            rayleighIntegral += 2.0f * kPi * val * dCos;
        }
        if (std::abs(rayleighIntegral - 1.0f) > 0.015f) {
            return fail("Rayleigh phase function failed energy conservation");
        }

        // Dual-Phase Blending check
        float dualZero = SculptureAtmosphereEngine::evaluateDualPhase(1.0f, 0.5f, 0.0f);
        float rayleighZero = SculptureAtmosphereEngine::evaluateRayleigh(1.0f);
        if (std::abs(dualZero - rayleighZero) > 1e-4f) {
            return fail("DualPhase blend at 0.0 != Rayleigh");
        }
    }

    // -------------------------------------------------------------------------
    // Test 2: Beer-Lambert Multi-Spectral Transmittance Invariants
    // -------------------------------------------------------------------------
    {
        const SculptureVec3 extinction{0.2f, 0.4f, 0.8f};
        const float d1 = 2.0f;
        const float d2 = 3.0f;

        const auto T1 = SculptureAtmosphereEngine::evaluateTransmittance(extinction, d1);
        const auto T2 = SculptureAtmosphereEngine::evaluateTransmittance(extinction, d2);
        const auto TCombined = SculptureAtmosphereEngine::evaluateTransmittance(extinction, d1 + d2);

        if (std::abs((T1.x * T2.x) - TCombined.x) > 1e-5f ||
            std::abs((T1.y * T2.y) - TCombined.y) > 1e-5f ||
            std::abs((T1.z * T2.z) - TCombined.z) > 1e-5f) {
            return fail("Beer-Lambert multiplicative path composition violated");
        }

        // Blue light (higher extinction) attenuates faster than Red light
        if (T1.z >= T1.x) {
            return fail("Chromatic wavelength extinction order inverted");
        }
    }

    // -------------------------------------------------------------------------
    // Test 3: Stratified Atmospheric Height Fog Monotonicity
    // -------------------------------------------------------------------------
    {
        const float rho0 = 0.5f;
        const float H0 = 2.0f;

        const float densityGround = SculptureAtmosphereEngine::evaluateHeightFogDensity({0.0f, 0.0f, 0.0f}, rho0, H0);
        const float densityHigh = SculptureAtmosphereEngine::evaluateHeightFogDensity({0.0f, 5.0f, 0.0f}, rho0, H0);

        if (std::abs(densityGround - rho0) > 1e-4f) {
            return fail("Ground level fog density != base density");
        }
        if (densityHigh >= densityGround || densityHigh <= 0.0f) {
            return fail("Height fog density does not decay monotonically with altitude");
        }
    }

    // -------------------------------------------------------------------------
    // Test 4: In-Scattering Volumetric Camera Ray March
    // -------------------------------------------------------------------------
    {
        AtmosphericVolumeConfig config{};
        config.sunDirection = {0.0f, 1.0f, 0.0f};
        config.sunRadiance = {4.0f, 3.5f, 3.0f};
        config.marchSteps = 32;

        const SculptureVec3 rayOrigin{0.0f, 1.0f, -5.0f};
        const SculptureVec3 rayDir{0.0f, 0.0f, 1.0f};

        const auto result = SculptureAtmosphereEngine::integrateInScattering(
            rayOrigin, rayDir, 10.0f, config
        );

        if (result.inScatteringLinear.x <= 0.0f || result.inScatteringLinear.y <= 0.0f || result.inScatteringLinear.z <= 0.0f) {
            return fail("In-scattered radiance must be strictly positive");
        }
        if (result.transmittanceLinear.x <= 0.0f || result.transmittanceLinear.x >= 1.0f) {
            return fail("Ray transmittance out of physical range (0, 1)");
        }
        if (result.opticalDepth <= 0.0f) {
            return fail("Optical depth must be positive");
        }
    }

    // -------------------------------------------------------------------------
    // Test 5: Radial Sun Shaft God-Ray Burst
    // -------------------------------------------------------------------------
    {
        const SculptureVec3 sunPos{0.5f, 0.5f, 0.0f};
        const SculptureVec3 sunColor{2.0f, 1.8f, 1.2f};

        const auto centerShaft = SculptureAtmosphereEngine::computeSunShaftBurst(
            {0.5f, 0.5f, 0.0f}, sunPos, sunColor
        );
        const auto edgeShaft = SculptureAtmosphereEngine::computeSunShaftBurst(
            {0.1f, 0.1f, 0.0f}, sunPos, sunColor
        );

        if (centerShaft.x <= edgeShaft.x || centerShaft.y <= edgeShaft.y) {
            return fail("Radial sun shaft burst intensity should be strongest near sun epicenter");
        }
    }

    // -------------------------------------------------------------------------
    // Test 6: Multi-Layer Thin-Film Airy Interference & Cauchy Chromatic Dispersion
    // -------------------------------------------------------------------------
    {
        // 1. Thin-Film Airy Multi-Beam Interference
        for (float deg = 0.0f; deg < 88.0f; deg += 10.0f) {
            float rad = deg * 3.14159265f / 180.0f;
            float cosTheta = std::cos(rad);
            for (float thickness = 100.0f; thickness <= 900.0f; thickness += 150.0f) {
                auto tf = SculptureVolumetricAtmosphere::evaluateThinFilmInterference(
                    cosTheta, thickness, 1.40f, 1.52f
                );
                if (tf.reflectance.x < 0.0f || tf.reflectance.x > 1.0f ||
                    tf.reflectance.y < 0.0f || tf.reflectance.y > 1.0f ||
                    tf.reflectance.z < 0.0f || tf.reflectance.z > 1.0f) {
                    return fail("Thin-film spectral reflectance out of bounds [0, 1]");
                }
                if (tf.averageReflectance < 0.0f || tf.averageReflectance > 1.0f) {
                    return fail("Thin-film average reflectance out of bounds [0, 1]");
                }
            }
        }

        // 2. Cauchy Chromatic Dispersion & Prismatic Refraction
        const SculptureVec3 incident{0.70710678f, -0.70710678f, 0.0f}; // 45-degree angle
        const SculptureVec3 normal{0.0f, 1.0f, 0.0f};
        const auto dispersion = SculptureVolumetricAtmosphere::evaluateCauchyDispersion(
            incident, normal, 1.50f, 0.0050f
        );

        if (dispersion.totalInternalReflection) {
            return fail("Cauchy refraction at 45 deg should not cause total internal reflection");
        }
        if (dispersion.angularSeparationRadians <= 0.0f || !std::isfinite(dispersion.angularSeparationRadians)) {
            return fail("Cauchy chromatic angular separation must be strictly positive");
        }

        float lenR = std::sqrt(dispersion.refractedRed.x * dispersion.refractedRed.x +
                               dispersion.refractedRed.y * dispersion.refractedRed.y +
                               dispersion.refractedRed.z * dispersion.refractedRed.z);
        float lenB = std::sqrt(dispersion.refractedBlue.x * dispersion.refractedBlue.x +
                               dispersion.refractedBlue.y * dispersion.refractedBlue.y +
                               dispersion.refractedBlue.z * dispersion.refractedBlue.z);

        if (std::abs(lenR - 1.0f) > 1e-3f || std::abs(lenB - 1.0f) > 1e-3f) {
            return fail("Refracted spectral vectors not normalized");
        }
    }

    std::printf("[AtmosphereEngine] All Volumetric Participating Media & God-Ray tests PASSED successfully.\n");
    return 0;
}
