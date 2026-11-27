#include "mgfx/pbr/Atmosphere.h"
#include <glm/glm.hpp>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>

using glm::vec2;
using glm::vec3;
using glm::vec4;
using glm::clamp;
using glm::dot;
using glm::length;
using glm::max;
using glm::mix;
using glm::normalize;
using glm::smoothstep;
using std::pow;

mgfx::pbr::AtmosphereBlock atmos{};
struct View {
    vec4 eyePosWorld{0.0f};
    vec4 sunDirParam{0.0f, 1.0f, 0.0f, 0.0f};
    vec4 sunColorScatter{1.0f};
    vec4 weatherParams{0.0f};
} view;
struct Settings { float time = 0.0f; } settings;

// Both shader paths receive the same already reconstructed normalized ray.
// Their real projection functions were independently compared in source.
vec3 testRay{0.0f, 1.0f, 0.0f};
vec3 reconstructWorldPos(vec2, float) { return testRay; }
vec3 reconstructWorldPosFar(vec2) { return testRay; }
float fogNoise(vec3) { std::abort(); } // dry views must never evaluate clouds

#include "scene_post_glsl.h"

void require(bool condition, const char* label) {
    if (!condition) { std::cerr << "FAIL " << label << '\n'; std::exit(1); }
}
bool near(vec3 a, vec3 b) { return length(a - b) < 1e-5f; }

int main() {
    mgfx::pbr::Atmosphere authored{};
    const auto evaluate = [&](const char* label) {
        for (vec3 ray : {vec3(0.0f, 1.0f, 0.0f), vec3(1.0f, 0.0f, 0.0f),
                         normalize(vec3(0.3f, -0.4f, 0.8f))}) {
            testRay = ray;
            require(near(fullBackgroundRadiance(vec2(0.5f)),
                         leanBackgroundRadiance(vec2(0.5f))), label);
        }
    };

    authored.worldRadiance = 0.0f; // Nonzero tints remain valid.
    atmos = mgfx::pbr::packAtmosphereBlock(authored, true, false, 0.0f);
    evaluate("zero radiance");
    testRay = vec3(0.0f, 1.0f, 0.0f);
    require(!near(fullBackgroundRadiance(vec2(0.5f)), preFixBackgroundRadiance(vec2(0.5f))),
            "old zero-radiance behavior must fail");

    authored.worldRadiance = std::numeric_limits<float>::quiet_NaN();
    atmos = mgfx::pbr::packAtmosphereBlock(authored, true, false, 0.0f);
    evaluate("sanitized radiance");

    authored.worldRadiance = 1.0f;
    atmos = mgfx::pbr::packAtmosphereBlock(authored, true, false, 0.0f, 0.96f);
    evaluate("sun-suppression lane");
    testRay = vec3(0.0f, 1.0f, 0.0f);
    require(!near(fullBackgroundRadiance(vec2(0.5f)), preFixBackgroundRadiance(vec2(0.5f))),
            "old sun-suppression behavior must fail");

    for (float radiance : {0.001f, 0.01f, 0.011f, 0.3f, 3.2f}) {
        authored.worldRadiance = radiance;
        atmos = mgfx::pbr::packAtmosphereBlock(authored, true, false, 0.0f);
        evaluate("positive radiance");
    }
    std::cout << "PASS packed lean/full GLSL backgrounds and pre-fix controls\n";
}
