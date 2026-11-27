#include <iostream>
#include <cassert>
#include <cmath>
#include <vector>
#include <string>
#include <algorithm>

#include "SculptureProgram.h"
#include "SculpturePresets.h"
#include "SculptureSerializer.h"
#include "SculptureGpuAbi.h"
#include "SculptureParameterRegistry.h"
#include "SculptureModulator.h"
#include "SculpturePresentationDirector.h"

using namespace epi_sculpt;

void testAiryThinFilmReflectance() {
    std::cout << "[TestThinFilmIridescence] Testing Airy multi-beam reflectance equations..." << std::endl;

    // Test across range of incidence angles and thicknesses
    for (float deg = 0.0f; deg < 89.0f; deg += 5.0f) {
        float rad = deg * 3.14159265f / 180.0f;
        float cosTheta = std::cos(rad);

        for (float thickness = 100.0f; thickness <= 1000.0f; thickness += 100.0f) {
            mgfx::math::vec3 R = SculpturePresentationDirector::evaluateThinFilmReflectance(cosTheta, thickness, 1.45f, 1.0f);
            
            // Energy conservation bounds
            assert(R.x >= 0.0f && R.x <= 1.0f && "Red reflectance bounded in [0, 1]");
            assert(R.y >= 0.0f && R.y <= 1.0f && "Green reflectance bounded in [0, 1]");
            assert(R.z >= 0.0f && R.z <= 1.0f && "Blue reflectance bounded in [0, 1]");
        }
    }

    // Verify constructive interference variation (peaks and troughs as thickness shifts)
    mgfx::math::vec3 R_thick1 = SculpturePresentationDirector::evaluateThinFilmReflectance(1.0f, 250.0f, 1.45f, 1.0f);
    mgfx::math::vec3 R_thick2 = SculpturePresentationDirector::evaluateThinFilmReflectance(1.0f, 450.0f, 1.45f, 1.0f);
    float diff = std::abs(R_thick1.x - R_thick2.x) + std::abs(R_thick1.y - R_thick2.y) + std::abs(R_thick1.z - R_thick2.z);
    assert(diff > 0.05f && "Thickness modulation must cause physical spectral interference shifts");

    std::cout << "  -> Energy conservation and spectral interference validated." << std::endl;
}

void testAnisotropicTangentFrame() {
    std::cout << "[TestThinFilmIridescence] Testing anisotropic tangent frame orthonormality..." << std::endl;

    const std::vector<mgfx::math::vec3> normals = {
        {0.0f, 1.0f, 0.0f},
        {1.0f, 0.0f, 0.0f},
        {0.0f, 0.0f, 1.0f},
        glm::normalize(mgfx::math::vec3(0.577f, 0.577f, 0.577f)),
        glm::normalize(mgfx::math::vec3(-0.3f, 0.8f, -0.5f))
    };

    const std::vector<mgfx::math::vec3> velocities = {
        {1.0f, 0.0f, 0.5f},
        {-0.2f, 0.7f, 0.3f},
        {0.0f, 0.0f, 0.0f}, // zero velocity fallback
        {0.8f, -0.4f, 0.2f}
    };

    for (const auto& n : normals) {
        for (const auto& v : velocities) {
            auto [t, b] = SculpturePresentationDirector::computeAnisotropicTangentFrame(n, v);
            
            // Length checks
            assert(std::abs(glm::length(t) - 1.0f) < 1e-3f && "Tangent must be unit length");
            assert(std::abs(glm::length(b) - 1.0f) < 1e-3f && "Bitangent must be unit length");

            // Orthogonality checks
            assert(std::abs(glm::dot(n, t)) < 1e-3f && "Normal and tangent must be orthogonal");
            assert(std::abs(glm::dot(n, b)) < 1e-3f && "Normal and bitangent must be orthogonal");
            assert(std::abs(glm::dot(t, b)) < 1e-3f && "Tangent and bitangent must be orthogonal");
        }
    }

    std::cout << "  -> Orthonormal tangent frame construction verified across all test orientations." << std::endl;
}

void testGpuAbiParity() {
    std::cout << "[TestThinFilmIridescence] Testing GPU ABI ID parity..." << std::endl;

    assert(gpu_abi::colorEffectId(ColorEffectType::ThinFilmIridescence) == 9U);

    SculptureProgramParams params{};
    params.colorEffect = ColorEffectType::ThinFilmIridescence;
    params.filmThickness = 550.0f;
    params.filmIOR = 1.48f;

    gpu_abi::SculptureProgramParamsGpu gpuParams = gpu_abi::packProgramParams(params);
    assert(gpuParams.colorEffectId == 9U);
    assert(gpuParams.abiVersion == gpu_abi::kVersion);

    std::cout << "  -> GPU ABI packed colorEffectId=9 correctly." << std::endl;
}

void testPreset18AndSerialization() {
    std::cout << "[TestThinFilmIridescence] Testing Preset 18 and parameter serialization roundtrip..." << std::endl;

    auto presets = sculpturePresets();
    assert(presets.size() >= 18U && "Catalog must contain at least 18 presets");

    const auto& p18 = presets[16]; // index 16 = Iridescent Soap-Film Continuum
    assert(p18.name == "Iridescent Soap-Film Continuum");
    assert(p18.params.colorEffect == ColorEffectType::ThinFilmIridescence);
    assert(std::abs(p18.params.filmThickness - 520.0f) < 1e-4f);
    assert(std::abs(p18.params.filmIOR - 1.42f) < 1e-4f);

    std::string textPayload = SculptureSerializer::serialize(p18.params);
    assert(!textPayload.empty());

    auto restoredOpt = SculptureSerializer::deserialize(textPayload);
    assert(restoredOpt.has_value());
    const auto& restored = restoredOpt.value();
    assert(restored.colorEffect == ColorEffectType::ThinFilmIridescence);
    assert(std::abs(restored.filmThickness - p18.params.filmThickness) < 1e-4f);
    assert(std::abs(restored.filmIOR - p18.params.filmIOR) < 1e-4f);

    std::cout << "  -> Preset 18 parameter roundtrip validated with exact fidelity." << std::endl;
}

void testParameterRegistryAndModulation() {
    std::cout << "[TestThinFilmIridescence] Testing parameter registry reflection and modulation router..." << std::endl;

    bool foundThickness = false;
    bool foundIOR = false;
    for (const auto& meta : kFloatParams) {
        if (meta.name == "filmThickness") foundThickness = true;
        if (meta.name == "filmIOR") foundIOR = true;
    }
    assert(foundThickness && "filmThickness must be registered in kFloatParams");
    assert(foundIOR && "filmIOR must be registered in kFloatParams");

    ModulationRouter router;
    auto targetThickness = router.resolveTarget("filmThickness");
    assert(targetThickness != nullptr && "Router must resolve filmThickness target");

    SculptureProgramParams params{};
    params.filmThickness = 400.0f;
    targetThickness(params, 50.0f);
    assert(std::abs(params.filmThickness - 450.0f) < 1e-4f && "Target modification must apply delta");

    std::cout << "  -> Parameter registry and dynamic modulation routing verified." << std::endl;
}

int main() {
    std::cout << "==================================================" << std::endl;
    std::cout << "  Running Thin-Film Iridescence Unit Tests        " << std::endl;
    std::cout << "==================================================" << std::endl;

    testAiryThinFilmReflectance();
    testAnisotropicTangentFrame();
    testGpuAbiParity();
    testPreset18AndSerialization();
    testParameterRegistryAndModulation();

    std::cout << "==================================================" << std::endl;
    std::cout << "  [SUCCESS] All Thin-Film Iridescence tests PASS! " << std::endl;
    std::cout << "==================================================" << std::endl;
    return 0;
}
