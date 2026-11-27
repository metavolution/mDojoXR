#include "SculptureRaymarcher.h"
#include "SculptureProgram.h"
#include "SculptureParameterRegistry.h"
#include "SculptureSerializer.h"

#include <cmath>
#include <cstdio>
#include <vector>

namespace {

int fail(const char* message) {
    std::fprintf(stderr, "[VolumetricInscattering] FAIL: %s\n", message);
    return 1;
}

} // namespace

int main() {
    // -------------------------------------------------------------------------
    // Test 1: Henyey-Greenstein Phase Normalization & Asymmetry
    // -------------------------------------------------------------------------
    {
        constexpr float kPi = 3.14159265358979323846f;

        // Isotropic case g = 0
        const float isoPhase = epi_sculpt::SculptureRaymarcher::evaluateHenyeyGreenstein(0.0f, 0.0f);
        const float expectedIso = 1.0f / (4.0f * kPi);
        if (std::abs(isoPhase - expectedIso) > 1.0e-5f) {
            return fail("Isotropic Henyey-Greenstein phase != 1/(4*pi)");
        }

        // Forward scattering asymmetry g = 0.6
        const float g = 0.6f;
        const float forwardPhase = epi_sculpt::SculptureRaymarcher::evaluateHenyeyGreenstein(1.0f, g);
        const float backwardPhase = epi_sculpt::SculptureRaymarcher::evaluateHenyeyGreenstein(-1.0f, g);
        if (forwardPhase <= backwardPhase) {
            return fail("Forward phase scattering <= backward phase scattering for g > 0");
        }

        // Numerical integration of sphere: int_0^pi Phi(cos theta, g) * 2*pi*sin(theta) dtheta = 1.0
        const int kSubdiv = 2000;
        const float dTheta = kPi / static_cast<float>(kSubdiv);
        float integral = 0.0f;

        for (int i = 0; i < kSubdiv; ++i) {
            const float theta = (static_cast<float>(i) + 0.5f) * dTheta;
            const float cosTheta = std::cos(theta);
            const float phaseVal = epi_sculpt::SculptureRaymarcher::evaluateHenyeyGreenstein(cosTheta, g);
            integral += phaseVal * (2.0f * kPi * std::sin(theta)) * dTheta;
        }

        if (std::abs(integral - 1.0f) > 0.005f) {
            return fail("Henyey-Greenstein sphere integral != 1.0 (normalization violation)");
        }
    }

    // -------------------------------------------------------------------------
    // Test 2: Beer-Lambert Optical Transmittance Invariants
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculptureRaymarchConfig config{};
        config.enableVolumetricFog = true;
        config.fogDensityScale = 1.0f;
        config.volumetricSteps = 32;

        epi_sculpt::SculptureRaymarcher raymarcher(config);

        epi_sculpt::SculptureProgramParams params{};
        params.volumetricDensityScale = 1.0f;
        params.fogAnisotropy = 0.4f;

        epi_sculpt::SculptureProgram program(params);

        // Ray shooting through center where spatial density is present
        const epi_sculpt::SculptureRay ray{
            .origin = {0.0f, 0.0f, -4.0f},
            .direction = {0.0f, 0.0f, 1.0f}
        };

        const auto hit = raymarcher.marchVolumetricRay(ray, program, 1.0f, 0.5f);

        if (hit.transmittance < 0.0f || hit.transmittance > 1.0f) {
            return fail("Transmittance is outside valid range [0.0, 1.0]");
        }

        if (std::isnan(hit.volumetricR) || std::isnan(hit.volumetricG) || std::isnan(hit.volumetricB)) {
            return fail("Volumetric in-scattering produced NaN");
        }

        if (hit.volumetricR < 0.0f || hit.volumetricG < 0.0f || hit.volumetricB < 0.0f) {
            return fail("Volumetric in-scattering produced negative radiance");
        }
    }

    // -------------------------------------------------------------------------
    // Test 3: Zero-Density Transparency
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculptureRaymarchConfig config{};
        config.enableVolumetricFog = true;

        epi_sculpt::SculptureRaymarcher raymarcher(config);

        epi_sculpt::SculptureProgramParams params{};
        params.volumetricDensityScale = 0.0f; // Disable volumetric density

        epi_sculpt::SculptureProgram program(params);

        const epi_sculpt::SculptureRay ray{
            .origin = {0.0f, 0.0f, -4.0f},
            .direction = {0.0f, 0.0f, 1.0f}
        };

        const auto hit = raymarcher.marchVolumetricRay(ray, program, 1.0f, 0.5f);

        if (std::abs(hit.transmittance - 1.0f) > 1.0e-5f) {
            return fail("Transmittance != 1.0 when volumetricDensityScale == 0");
        }

        if (hit.volumetricR != 0.0f || hit.volumetricG != 0.0f || hit.volumetricB != 0.0f) {
            return fail("In-scattering != 0 when volumetricDensityScale == 0");
        }
    }

    // -------------------------------------------------------------------------
    // Test 4: Parameter Reflection & Serialization
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculptureProgramParams original{};
        original.volumetricDensityScale = 0.82f;
        original.fogAnisotropy = 0.65f;

        const std::string text = epi_sculpt::SculptureSerializer::serialize(original);
        const auto deserialized = epi_sculpt::SculptureSerializer::deserialize(text);

        if (!deserialized.has_value()) {
            return fail("SculptureSerializer failed to deserialize volumetric params");
        }

        if (std::abs(deserialized->volumetricDensityScale - 0.82f) > 1.0e-5f
            || std::abs(deserialized->fogAnisotropy - 0.65f) > 1.0e-5f) {
            return fail("Volumetric parameters corrupted on serialization roundtrip");
        }

        // Verify presence in kFloatParams reflection table
        bool foundDensity = false;
        bool foundAnisotropy = false;
        for (const auto& meta : epi_sculpt::kFloatParams) {
            if (meta.name == "volumetricDensityScale") foundDensity = true;
            if (meta.name == "fogAnisotropy") foundAnisotropy = true;
        }

        if (!foundDensity || !foundAnisotropy) {
            return fail("Volumetric params missing from kFloatParams reflection registry");
        }
    }

    std::printf("[VolumetricInscattering] PASS: Henyey-Greenstein phase, Beer-Lambert transmittance, in-scattering, and parameter reflection validated.\n");
    return 0;
}
