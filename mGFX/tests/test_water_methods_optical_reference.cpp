#include "../../3dEpiSculpTMorph/WaterMethodsOpticalReferenceCheck.h"
#include <mgfx/math/Projection.h>
#include <glm/gtc/packing.hpp>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace epi_sculpt;
using namespace epi_sculpt::water_methods;
namespace {
void require(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
}
int main() try {
    mgfx::SceneColorProbeResult result;
    result.status = mgfx::SceneColorProbeStatus::Completed;
    result.submissionSerial = 7;
    result.targetGeneration = 3;
    result.refractionEnabled = true;
    result.view.sceneExtent = {3, 3};
    result.view.outputExtent = {3, 3};
    result.view.eye = {0, 3, 0};
    const auto camera = mgfx::math::lookAt(result.view.eye, mgfx::math::vec3(0), mgfx::math::vec3(0, 0, -1));
    const auto projection = mgfx::math::perspectiveVk(1.57079632679f, 1.0f, 0.1f, 100.0f);
    result.view.inverseViewProjection = glm::inverse(projection * camera);
    for (int mode = 0; mode < 3; ++mode) {
        water::WaterOpticalProfile profile;
        profile.transmissionAtDistance = mode == 1 ? std::array<float, 3>{1, 1, 1} : std::array<float, 3>{.4f, .7f, .9f};
        profile.mediumEnabled = mode != 2;
        // Independent closed-form ray through a 90-degree square camera.
        for (unsigned y = 0; y < 3; ++y) for (unsigned x = 0; x < 3; ++x) {
            const float nx = 2.0f * (float(x) + .5f) / 3.0f - 1.0f;
            const float ny = 2.0f * (float(y) + .5f) / 3.0f - 1.0f;
            const float q = nx * nx + ny * ny;
            const float d = 1.0f / std::sqrt(1.0f - q / (1.0f + q) / (profile.ior * profile.ior));
            const unsigned i = (y * 3 + x) * 4;
            for (unsigned c = 0; c < 3; ++c)
                result.rgba16f[i+c] = glm::packHalf1x16(.8f * (profile.mediumEnabled ? std::pow(profile.transmissionAtDistance[c], d) : 1.0f)
                    + (c == 2 ? MGFX_WATER_DIAGNOSTIC_BLUE_MARKER : 0.0f));
            result.rgba16f[i+3] = glm::packHalf1x16(1.0f);
        }
        auto check = checkReferenceOptics(result, profile);
        require(check.passed && check.maxError < .001f, "valid absorption or identity failed");
        result.rgba16f[2] = glm::packHalf1x16(.8f); // uncovered opaque receiver
        require(!checkReferenceOptics(result, profile).passed, "uncovered receiver impersonated water");
        result.rgba16f[2] = glm::packHalf1x16(2.8f);
        result.rgba16f[0] = glm::packHalf1x16(8.0f);
        require(!checkReferenceOptics(result, profile).passed, "miss sentinel accepted");
        result.rgba16f[0] = glm::packHalf1x16(std::numeric_limits<float>::quiet_NaN());
        require(!checkReferenceOptics(result, profile).passed, "nonfinite sample accepted");
        result.rgba16f[0] = glm::packHalf1x16(.05f);
        require(!checkReferenceOptics(result, profile).passed, "large color error accepted");
    }
    for (unsigned i = 0; i < 9; ++i) {
        result.rgba16f[i*4] = result.rgba16f[i*4+1] = glm::packHalf1x16(.8f);
        result.rgba16f[i*4+2] = glm::packHalf1x16(2.8f);
        result.rgba16f[i*4+3] = glm::packHalf1x16(1.0f);
    }
    water::WaterOpticalProfile clear;
    require(checkReferenceOptics(result, clear).passed, "valid neutral control failed");
    result.refractionEnabled = false;
    require(!checkReferenceOptics(result, clear).passed, "inactive refraction accepted");
    result.refractionEnabled = true;
    result.submissionSerial = 0;
    require(!checkReferenceOptics(result, water::WaterOpticalProfile{}).passed, "unsubmitted probe accepted");
    return 0;
} catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
