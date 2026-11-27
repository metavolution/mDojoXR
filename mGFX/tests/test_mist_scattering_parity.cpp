// The runner adapts the actual GLSL helper's array constructors and includes it
// here, so this executes the shader formulas rather than a second CPU mirror.
#include "ExperimentMistOptics.h"
#include <glm/glm.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>

using glm::vec3;
using glm::length;
using std::max;
using std::sqrt;
using std::pow;
static int shaderExpCalls = 0;
static float countedShaderExp(float value) {
    ++shaderExpCalls;
    return std::exp(value);
}
#include "mist_scattering_cpu.hpp"

int main() {
    using namespace epi_sculpt;
    ExperimentMistOpticalSample mist{};
    mist.liquidWaterContentKgPerM3 = 1.0f;
    mist.meanRadiusMeters = 0.0002f;
    ExperimentMistOpticsConfig config{};
    config.rainbowBaseWidthRadians = 0.004f;
    config.rainbowVarianceWidthScale = 0.001f;
    config.rainbowVelocityWidthScale = 0.0002f;
    // A zero setting must produce positive zero without any band exponentials,
    // including for finite degenerate radius, variance and width inputs.
    for (float intensity : {0.0f, -0.0f}) for (float angle : {-2.0f, 0.0f, 0.73f, 2.0f})
        for (float radius : {0.0f, 0.0002f}) for (float variance : {0.0f, 4.0e-10f}) {
            const int before = shaderExpCalls;
            const vec3 actual = primaryRainbowRadiance(angle, radius, variance, 0.004f,
                                                       0.001f, intensity, vec3(3.0f, 4.0f, 0.0f), 0.0002f);
            if (shaderExpCalls != before || actual.x != 0.0f || actual.y != 0.0f || actual.z != 0.0f ||
                std::signbit(actual.x) || std::signbit(actual.y) || std::signbit(actual.z)) {
                std::cerr << "Disabled rainbow must return positive zero without exponentials\n";
                return 1;
            }
        }
    const auto reference = evaluateExperimentPrimaryRainbow(mist, {0, 1, 0}, {0, 1, 0}, config);
    for (int mode = 0; mode < 3; ++mode) {
        mist.radiusVarianceM2 = mode == 1 ? 4.0e-10f : 0.0f;
        mist.meanVelocityMetersPerSecond = mode == 2 ? SculptureVec3{3, 4, 0} : SculptureVec3{};
        for (float peak : reference.primaryAngleRadians) for (float offset : {-0.008f, 0.0f, 0.006f}) {
            const float angle = peak + offset;
            const auto expected = evaluateExperimentPrimaryRainbow(mist, {0, 1, 0},
                {std::sin(angle), std::cos(angle), 0}, config);
            const int before = shaderExpCalls;
            const vec3 actual = primaryRainbowRadiance(angle, mist.meanRadiusMeters, mist.radiusVarianceM2,
                config.rainbowBaseWidthRadians, config.rainbowVarianceWidthScale, config.rainbowIntensity,
                vec3(mist.meanVelocityMetersPerSecond.x, mist.meanVelocityMetersPerSecond.y,
                     mist.meanVelocityMetersPerSecond.z), config.rainbowVelocityWidthScale);
            if (shaderExpCalls - before != 6) {
                std::cerr << "Enabled rainbow must evaluate six exponentials\n";
                return 1;
            }
            const vec3 cpu(expected.linearRgb.x, expected.linearRgb.y, expected.linearRgb.z);
            if (glm::length(actual - cpu) > 0.1f) {
                std::cerr << "Rainbow GLSL/CPU mismatch at angle " << angle << " mode " << mode << '\n';
                return 1;
            }
        }
    }
    if (!(hgPhase(1.0f, 0.55f) > 5.0f * hgPhase(-1.0f, 0.55f))) {
        std::cerr << "Forward scattering phase is inverted\n";
        return 1;
    }
    std::cout << "Disabled rainbow uses no exponentials; enabled rainbow uses six and agrees with CPU optics\n";
}
