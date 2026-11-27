#include "SculptureRaymarcher.h"
#include "SculptureProgram.h"
#include "SculpturePresets.h"

#include <cassert>
#include <cmath>
#include <iostream>
#include <vector>

namespace {

constexpr float kPi = 3.14159265358979323846f;

void test_rayleigh_and_dual_phase_scattering() {
    std::cout << "[TestGodRaysHDR] Testing Rayleigh and Dual-Phase scattering models..." << std::endl;

    // Rayleigh symmetry check: P(1) == P(-1) > P(0)
    const float rayleighForward = epi_sculpt::SculptureRaymarcher::evaluateRayleigh(1.0f);
    const float rayleighBackward = epi_sculpt::SculptureRaymarcher::evaluateRayleigh(-1.0f);
    const float rayleighSide = epi_sculpt::SculptureRaymarcher::evaluateRayleigh(0.0f);

    assert(std::abs(rayleighForward - rayleighBackward) < 1e-6f);
    assert(rayleighForward > rayleighSide);
    assert(std::abs(rayleighForward - 2.0f * rayleighSide) < 1e-5f);

    // Dual-phase interpolation: blend=0.0 -> Rayleigh, blend=1.0 -> HenyeyGreenstein
    const float g = 0.6f;
    const float hgForward = epi_sculpt::SculptureRaymarcher::evaluateHenyeyGreenstein(1.0f, g);

    const float dualRayleigh = epi_sculpt::SculptureRaymarcher::evaluateDualPhase(1.0f, g, 0.0f);
    const float dualHG = epi_sculpt::SculptureRaymarcher::evaluateDualPhase(1.0f, g, 1.0f);
    const float dualMid = epi_sculpt::SculptureRaymarcher::evaluateDualPhase(1.0f, g, 0.5f);

    assert(std::abs(dualRayleigh - rayleighForward) < 1e-6f);
    assert(std::abs(dualHG - hgForward) < 1e-6f);
    assert(std::abs(dualMid - 0.5f * (rayleighForward + hgForward)) < 1e-6f);

    std::cout << "  [PASS] Rayleigh phase symmetry and dual-phase blending verified." << std::endl;
}

void test_aces_tone_mapping() {
    std::cout << "[TestGodRaysHDR] Testing ACES Narkowicz HDR tone mapping..." << std::endl;

    // Zero input produces near-zero / black output
    const epi_sculpt::SculptureVec3 black{0.0f, 0.0f, 0.0f};
    const epi_sculpt::SculptureVec3 mappedBlack = epi_sculpt::SculptureRaymarcher::acesToneMap(black);
    assert(mappedBlack.x < 0.25f);
    assert(mappedBlack.y < 0.25f);
    assert(mappedBlack.z < 0.25f);

    // Monotonicity: larger HDR radiance maps to larger or equal LDR value
    const epi_sculpt::SculptureVec3 mid{1.0f, 2.0f, 4.0f};
    const epi_sculpt::SculptureVec3 mappedMid = epi_sculpt::SculptureRaymarcher::acesToneMap(mid);
    assert(mappedMid.x < mappedMid.y);
    assert(mappedMid.y < mappedMid.z);

    // Shoulder asymptote: extreme high radiance is bounded <= 1.0
    const epi_sculpt::SculptureVec3 extreme{50.0f, 100.0f, 1000.0f};
    const epi_sculpt::SculptureVec3 mappedExtreme = epi_sculpt::SculptureRaymarcher::acesToneMap(extreme);
    assert(mappedExtreme.x <= 1.0f && mappedExtreme.x >= 0.0f);
    assert(mappedExtreme.y <= 1.0f && mappedExtreme.y >= 0.0f);
    assert(mappedExtreme.z <= 1.0f && mappedExtreme.z >= 0.0f);

    std::cout << "  [PASS] ACES tone mapping bounds and monotonicity verified." << std::endl;
}

void test_volumetric_light_shafts_and_render_image() {
    std::cout << "[TestGodRaysHDR] Testing multi-threaded renderImage viewport synthesis..." << std::endl;

    epi_sculpt::SculptureRaymarchConfig config{};
    config.enableVolumetricFog = true;
    config.fogDensityScale = 0.8f;
    config.volumetricSteps = 16;
    config.enableAcesToneMapping = true;
    config.mieRayleighBlend = 0.65f;

    epi_sculpt::SculptureRaymarcher raymarcher(config);

    const auto presets = epi_sculpt::sculpturePresets();
    assert(!presets.empty());
    epi_sculpt::SculptureProgram program(presets[0].params);

    constexpr std::uint32_t width = 64;
    constexpr std::uint32_t height = 64;
    std::vector<float> rgbBuffer;

    const epi_sculpt::SculptureVec3 cameraPos{0.0f, 0.0f, -3.5f};
    const epi_sculpt::SculptureVec3 cameraTarget{0.0f, 0.0f, 0.0f};
    const epi_sculpt::SculptureVec3 cameraUp{0.0f, 1.0f, 0.0f};
    const float fov = 45.0f * (kPi / 180.0f);

    raymarcher.renderImage(
        width, height,
        cameraPos, cameraTarget, cameraUp, fov,
        program, 1.0f, 0.5f,
        rgbBuffer, {}, 4
    );

    assert(rgbBuffer.size() == width * height * 3);

    float maxVal = 0.0f;
    for (float val : rgbBuffer) {
        assert(!std::isnan(val) && !std::isinf(val));
        assert(val >= 0.0f && val <= 1.0f);
        maxVal = std::max(maxVal, val);
    }
    assert(maxVal > 0.0f); // Image is not entirely pitch black

    std::cout << "  [PASS] Rendered " << width << "x" << height << " frame successfully (max intensity: "
              << maxVal << ")." << std::endl;
}

} // namespace

int main() {
    std::cout << "========================================================" << std::endl;
    std::cout << "  EPI2 - GOD RAYS & DUAL-PHASE HDR SCATTERING TEST" << std::endl;
    std::cout << "========================================================" << std::endl;

    test_rayleigh_and_dual_phase_scattering();
    test_aces_tone_mapping();
    test_volumetric_light_shafts_and_render_image();

    std::cout << "========================================================" << std::endl;
    std::cout << "  ALL GOD RAYS & DUAL-PHASE HDR CHECKS PASSED" << std::endl;
    std::cout << "========================================================" << std::endl;
    return 0;
}
