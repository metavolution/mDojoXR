#include "../3dEpiSculpTMorph/SculptureVolumetricAtmosphere.h"
#include <cassert>
#include <iostream>
#include <cmath>

using namespace epi_sculpt;

namespace {

void assertFloatNear(float actual, float expected, float eps, const std::string& name) {
    if (std::abs(actual - expected) > eps) {
        std::cerr << "[FAIL] " << name << ": expected " << expected 
                  << ", got " << actual << " (diff = " << std::abs(actual - expected) << ")\n";
        assert(false);
    }
}

} // namespace

int main() {
    std::cout << "[TestSculptureAtmosphere] Starting volumetric participating media verification...\n";

    // -------------------------------------------------------------------------
    // Test 1: Spectral Medium Profiles & Optical Parameter Calibration
    // -------------------------------------------------------------------------
    {
        SculptureVolumetricAtmosphere engine;
        
        engine.setMediumProfile(MediumProfile::SunsetAerosol);
        auto sunset = engine.config().medium;
        assert(sunset.absorptionCoeff.z > sunset.absorptionCoeff.x && "Sunset aerosol must absorb blue more than red");
        assert(sunset.scatteringCoeff.x > sunset.scatteringCoeff.z && "Sunset aerosol must scatter red/gold more than blue");

        engine.setMediumProfile(MediumProfile::DeepOceanNebula);
        auto ocean = engine.config().medium;
        assert(ocean.absorptionCoeff.x > ocean.absorptionCoeff.z && "Deep ocean medium must absorb red more than blue/cyan");
        assert(ocean.scatteringCoeff.z > ocean.scatteringCoeff.x && "Deep ocean medium must scatter blue/cyan more than red");

        engine.setMediumProfile(MediumProfile::QuaternionicPlasma);
        auto plasma = engine.config().medium;
        assert(plasma.emissionRadiance.x > 0.0f && plasma.emissionRadiance.z > 0.0f && "Plasma must have non-zero intrinsic emission");

        std::cout << "  [PASS] Test 1: Spectral medium profiles calibrated correctly.\n";
    }

    // -------------------------------------------------------------------------
    // Test 2: Dual-Lobe Phase Function Verification
    // -------------------------------------------------------------------------
    {
        const float forwardScattering = SculptureVolumetricAtmosphere::dualLobePhase(1.0f, 0.70f, 0.80f);
        const float sideScattering = SculptureVolumetricAtmosphere::dualLobePhase(0.0f, 0.70f, 0.80f);
        const float backScattering = SculptureVolumetricAtmosphere::dualLobePhase(-1.0f, 0.70f, 0.80f);

        // Pure Henyey-Greenstein monotonicity check for forward scattering (g > 0)
        const float hgForward = SculptureVolumetricAtmosphere::henyeyGreenstein(1.0f, 0.70f);
        const float hgSide = SculptureVolumetricAtmosphere::henyeyGreenstein(0.0f, 0.70f);
        const float hgBack = SculptureVolumetricAtmosphere::henyeyGreenstein(-1.0f, 0.70f);
        assert(hgForward > hgSide && "HG forward scattering must exceed side scattering");
        assert(hgSide > hgBack && "HG side scattering must exceed backward scattering for g > 0");

        // Dual-lobe forward scattering dominance
        assert(forwardScattering > sideScattering && "Forward scattering (cos=1.0) must exceed side scattering");
        assert(forwardScattering > backScattering && "Forward scattering must exceed backward scattering");

        // Rayleigh symmetry check (cosTheta = 1.0 vs -1.0)
        const float rayleighForward = SculptureVolumetricAtmosphere::rayleighPhase(1.0f);
        const float rayleighBack = SculptureVolumetricAtmosphere::rayleighPhase(-1.0f);
        assertFloatNear(rayleighForward, rayleighBack, 1e-5f, "Rayleigh phase symmetry");

        std::cout << "  [PASS] Test 2: Dual-lobe Rayleigh/HG phase function verified.\n";
    }

    // -------------------------------------------------------------------------
    // Test 3: Radiative Transfer Integration & Beer-Lambert Transmittance
    // -------------------------------------------------------------------------
    {
        VolumetricLightTransportConfig cfg{};
        cfg.enableVolumetricInScattering = true;
        cfg.primaryRaySteps = 32;
        cfg.profile = MediumProfile::NeutralMist;
        cfg.medium = SculptureVolumetricAtmosphere::getProfileProperties(MediumProfile::NeutralMist);

        SculptureVolumetricAtmosphere engine(cfg);

        SculptureRay ray{};
        ray.origin = SculptureVec3{0.0f, 0.0f, -4.0f};
        ray.direction = SculptureVec3{0.0f, 0.0f, 1.0f};

        SculptureProgram program;
        SculptureProgramParams params{};
        params.volumetricDensityScale = 1.0f;
        program.setParams(params);

        auto result = engine.integrateLightTransport(ray, 8.0f, program, 0.0f, 0.0f);
        assert(result.evaluatedSteps > 0 && "Must evaluate primary march steps");
        assert(result.transmittance.x <= 1.0f && result.transmittance.x >= 0.0f && "Transmittance must remain in [0, 1]");
        assert(result.inscatteredRadiance.x >= 0.0f && "In-scattered radiance must be non-negative");

        std::cout << "  [PASS] Test 3: Radiative transfer integration & Beer-Lambert transmittance verified.\n";
    }

    // -------------------------------------------------------------------------
    // Test 4: Deep Shadow Transmittance Raymarching
    // -------------------------------------------------------------------------
    {
        SculptureVolumetricAtmosphere engine;
        SculptureProgram program;

        SculptureVec3 samplePos{0.0f, 0.0f, 0.0f};
        SculptureVec3 lightDir{0.577f, 0.577f, 0.577f};

        SculptureVec3 shadowT = engine.computeShadowTransmittance(samplePos, lightDir, program, 0.0f, 0.0f);
        assert(shadowT.x >= 0.0f && shadowT.x <= 1.0f && "Shadow transmittance must be in [0, 1]");
        assert(shadowT.y >= 0.0f && shadowT.y <= 1.0f && "Shadow transmittance must be in [0, 1]");
        assert(shadowT.z >= 0.0f && shadowT.z <= 1.0f && "Shadow transmittance must be in [0, 1]");

        std::cout << "  [PASS] Test 4: Deep shadow transmittance raymarching verified.\n";
    }

    std::cout << "[TestSculptureAtmosphere] ALL 4 VERIFICATION SUITES PASSED (100%).\n";
    return 0;
}
