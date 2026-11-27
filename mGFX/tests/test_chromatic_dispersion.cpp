#include "SculptureProgram.h"
#include "SculptureGpuAbi.h"
#include "SculpturePresets.h"
#include "SculptureSerializer.h"

#include <cassert>
#include <cmath>
#include <algorithm>
#include <iostream>
#include <string>
#include <vector>

namespace {

constexpr float kPi = 3.14159265358979323846f;

void test_cauchy_dispersion_and_fresnel_equations() {
    std::cout << "[TestChromaticDispersion] Testing Cauchy dispersion & Fresnel polarization math..." << std::endl;

    constexpr float n0 = 1.50f;
    constexpr float bDisp = 4.8e4f; // nm^2
    constexpr float lambdaRed = 650.0f; // nm
    constexpr float lambdaGreen = 532.0f; // nm
    constexpr float lambdaBlue = 450.0f; // nm

    auto evalCauchy = [&](float lambda) {
        return n0 + bDisp / (lambda * lambda);
    };

    const float nR = evalCauchy(lambdaRed);
    const float nG = evalCauchy(lambdaGreen);
    const float nB = evalCauchy(lambdaBlue);

    // Physical law: Shorter wavelength (blue) has higher refractive index than longer wavelength (red)
    assert(nB > nG);
    assert(nG > nR);
    assert(nR >= n0);

    // Fresnel reflectance at 45 degree angle of incidence
    constexpr float thetaI = kPi / 4.0f; // 45 degrees
    const float cosTheta = std::cos(thetaI);

    auto evalFresnel = [&](float n2) {
        float sinT2Sq = (1.0f - cosTheta * cosTheta) / (n2 * n2);
        float cosT2 = std::sqrt(std::max(1.0f - sinT2Sq, 0.0f));
        float rs = (cosTheta - n2 * cosT2) / (cosTheta + n2 * cosT2);
        float rp = (n2 * cosTheta - cosT2) / (n2 * cosTheta + cosT2);
        return 0.5f * (rs * rs + rp * rp);
    };

    const float rFresnelR = evalFresnel(nR);
    const float rFresnelG = evalFresnel(nG);
    const float rFresnelB = evalFresnel(nB);

    assert(rFresnelB > rFresnelR);
    assert(rFresnelR >= 0.0f && rFresnelB <= 1.0f);

    std::cout << "  [PASS] Cauchy dispersion confirmed: nR=" << nR
              << " < nG=" << nG << " < nB=" << nB
              << " | Fresnel R: rR=" << rFresnelR << " < rB=" << rFresnelB << std::endl;
}

void test_program_evaluation_with_chromatic_dispersion() {
    std::cout << "[TestChromaticDispersion] Testing SculptureProgram evaluation with ChromaticDispersion..." << std::endl;

    epi_sculpt::SculptureProgramParams params{};
    params.colorEffect = epi_sculpt::ColorEffectType::ChromaticDispersion;
    params.filmIOR = 1.55f;
    params.worldScale = 0.90f;

    epi_sculpt::SculptureProgram program{params};
    const auto snapshot = program.evaluate(1.5f, 0.8f);

    assert(!snapshot.samples.empty());
    bool sawNonZeroColor = false;
    for (const auto& sample : snapshot.samples) {
        assert(std::isfinite(sample.x) && std::isfinite(sample.y) && std::isfinite(sample.z));
        assert(std::isfinite(sample.r) && std::isfinite(sample.g) && std::isfinite(sample.b));
        assert(sample.r >= 0.0f && sample.r <= 1.0f);
        assert(sample.g >= 0.0f && sample.g <= 1.0f);
        assert(sample.b >= 0.0f && sample.b <= 1.0f);
        if (sample.r > 0.01f || sample.g > 0.01f || sample.b > 0.01f) {
            sawNonZeroColor = true;
        }
    }
    assert(sawNonZeroColor);

    assert(epi_sculpt::name(epi_sculpt::ColorEffectType::ChromaticDispersion) == "chromatic_dispersion");
    std::cout << "  [PASS] Program evaluation verified across " << snapshot.samples.size() << " samples." << std::endl;
}

void test_serializer_roundtrip_for_chromatic_dispersion() {
    std::cout << "[TestChromaticDispersion] Testing SculptureSerializer roundtrip..." << std::endl;

    epi_sculpt::SculptureWorldMode mode{};
    mode.params.colorEffect = epi_sculpt::ColorEffectType::ChromaticDispersion;
    mode.params.inner = epi_sculpt::InnerMap::CliffordHopf;
    mode.params.innerB = epi_sculpt::InnerMap::HyperbolicExponentialHomotopy;
    mode.params.seedType = epi_sculpt::SeedType::JuliaQuaternionicSlice;
    mode.params.filmIOR = 1.62f;

    const std::string serialized = epi_sculpt::SculptureSerializer::serializeWorldMode(mode);
    assert(serialized.find("colorEffect=10") != std::string::npos);

    const auto deserialized = epi_sculpt::SculptureSerializer::deserializeWorldMode(serialized);
    assert(deserialized.has_value());
    assert(deserialized->params.colorEffect == epi_sculpt::ColorEffectType::ChromaticDispersion);
    assert(deserialized->params.inner == epi_sculpt::InnerMap::CliffordHopf);
    assert(deserialized->params.seedType == epi_sculpt::SeedType::JuliaQuaternionicSlice);

    std::cout << "  [PASS] Serialization roundtrip preserved ChromaticDispersion token." << std::endl;
}

void test_gpu_abi_color_effect_id_parity() {
    std::cout << "[TestChromaticDispersion] Testing GPU ABI ID parity..." << std::endl;

    assert(epi_sculpt::gpu_abi::colorEffectId(epi_sculpt::ColorEffectType::ChromaticDispersion) == epi_sculpt::gpu_abi::kColorChromaticDispersion);
    assert(epi_sculpt::gpu_abi::kColorChromaticDispersion == 10U);

    epi_sculpt::SculptureProgramParams params{};
    params.colorEffect = epi_sculpt::ColorEffectType::ChromaticDispersion;
    const auto packed = epi_sculpt::gpu_abi::packProgramParams(params);
    assert(packed.colorEffectId == 10U);

    std::cout << "  [PASS] GPU ABI colorEffectId mapped to 10U." << std::endl;
}

void test_preset_25_chromatic_cathedral() {
    std::cout << "[TestChromaticDispersion] Testing Preset 25 (Chromatic Prismatic Birefringence Cathedral)..." << std::endl;

    const auto presets = epi_sculpt::sculpturePresets();
    const auto it = std::find_if(presets.begin(), presets.end(), [](const auto& p) {
        return p.name == "Chromatic Prismatic Birefringence Cathedral";
    });
    assert(it != presets.end());
    const auto& p25 = *it;
    assert(p25.name == "Chromatic Prismatic Birefringence Cathedral");
    assert(p25.params.colorEffect == epi_sculpt::ColorEffectType::ChromaticDispersion);
    assert(p25.params.worldScale <= 1.0f);

    epi_sculpt::SculptureProgram program{p25.params};
    const auto snapshot = program.evaluate(3.0f, 1.0f);
    assert(!snapshot.samples.empty());

    for (const auto& sample : snapshot.samples) {
        assert(std::abs(sample.x) <= 2.46f);
        assert(std::abs(sample.y) <= 2.16f);
        assert(std::abs(sample.z) <= 2.46f);
    }

    std::cout << "  [PASS] Preset 25 evaluated within bounded domain." << std::endl;
}

} // namespace

int main() {
    std::cout << "========================================================" << std::endl;
    std::cout << "  EPI2 - CHROMATIC OPTICAL DISPERSION VALIDATION" << std::endl;
    std::cout << "========================================================" << std::endl;

    test_cauchy_dispersion_and_fresnel_equations();
    test_program_evaluation_with_chromatic_dispersion();
    test_serializer_roundtrip_for_chromatic_dispersion();
    test_gpu_abi_color_effect_id_parity();
    test_preset_25_chromatic_cathedral();

    std::cout << "========================================================" << std::endl;
    std::cout << "  ALL CHROMATIC OPTICAL DISPERSION CHECKS PASSED" << std::endl;
    std::cout << "========================================================" << std::endl;
    return 0;
}
