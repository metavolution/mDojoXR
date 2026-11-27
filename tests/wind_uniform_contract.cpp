#include <array>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <iostream>
#include <limits>

#include "mgfx/pbr/ViewUniformPacker.h"

namespace {

using mgfx::math::vec3;
using mgfx::math::vec4;

vec4 packWind(vec3 direction, float speed, float time = 7.0f) {
    mgfx::pbr::ViewPackerFrameInput input{};
    input.weather.windDir = direction;
    input.weather.windSpeed = speed;
    input.elapsedTime = time;
    return mgfx::pbr::packViewUniformBlock({}, input).windParams;
}

bool require(bool condition, const char* message) {
    if (!condition) std::cerr << "FAIL: " << message << '\n';
    return condition;
}

bool bounded(vec4 actual) {
    // Independent wider calculation checks the stored floats, without a tolerance
    // that could hide a vector just outside the host's displacement envelope.
    const long double x = actual.x;
    const long double y = actual.y;
    const long double z = actual.z;
    const long double cap = mgfx::math::kMaxAdmittedWindSpeed;
    return std::isfinite(actual.x) && std::isfinite(actual.y) &&
           std::isfinite(actual.z) && std::isfinite(actual.w) &&
           x * x + y * y + z * z <= cap * cap;
}

bool checkExtremeFiniteInputs() {
    const float largest = std::numeric_limits<float>::max();
    bool ok = true;
    ok &= require(bounded(packWind(vec3(largest, 0.0f, 0.0f), 6.0f)),
                  "finite direction product overflow escaped admission");
    ok &= require(bounded(packWind(vec3(1e20f, 0.0f, 0.0f), 1.0f)),
                  "finite vector with overflowing float length escaped admission");
    ok &= require(bounded(packWind(vec3(largest, -largest, largest), largest)),
                  "multi-axis extreme direction escaped admission");
    return ok;
}

bool checkMeaningAndFallbacks() {
    bool ok = true;
    const vec4 shortWind = packWind(vec3(0.5f, 0.0f, 0.0f), 2.0f, -3.0f);
    ok &= require(shortWind == vec4(1.0f, 0.0f, 0.0f, -3.0f),
                  "under-cap non-unit direction was normalized or time changed");
    const vec4 signedWind = packWind(vec3(-0.5f, 0.25f, 0.0f), 2.0f);
    ok &= require(signedWind == vec4(-1.0f, 0.5f, 0.0f, 7.0f),
                  "under-cap signed direction changed");
    ok &= require(packWind(vec3(0.125f, 0.0f, 0.0f), 50.0f) ==
                      vec4(0.75f, 0.0f, 0.0f, 7.0f),
                  "speed was not admitted before applying a non-unit direction");
    const vec4 capped = packWind(vec3(3.0f, 0.0f, 4.0f), 50.0f);
    ok &= require(bounded(capped) && std::abs(capped.x - 3.6f) < 1e-6f &&
                  capped.y == 0.0f && std::abs(capped.z - 4.8f) < 1e-6f,
                  "capped wind lost direction or speed envelope");

    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    for (const float invalid : {nan, inf, -inf}) {
        for (int axis = 0; axis < 3; ++axis) {
            vec3 direction(0.25f, -0.5f, 0.75f);
            direction[axis] = invalid;
            ok &= require(packWind(direction, 2.0f) == vec4(2.0f, 0.0f, 0.0f, 7.0f),
                          "nonfinite direction no longer uses whole-vector +X fallback");
        }
        ok &= require(packWind(vec3(1.0f), invalid) == vec4(0.0f, 0.0f, 0.0f, 7.0f),
                      "nonfinite speed no longer disables wind");
        ok &= require(packWind(vec3(0.5f, 0.0f, 0.0f), 2.0f, invalid) ==
                          vec4(1.0f, 0.0f, 0.0f, 0.0f),
                      "nonfinite time fallback changed wind or remained nonfinite");
    }
    for (const float speed : {0.0f, -1.0f, -inf}) {
        ok &= require(packWind(vec3(1.0f), speed) == vec4(0.0f, 0.0f, 0.0f, 7.0f),
                      "nonpositive speed produced wind");
    }
    ok &= require(packWind(vec3(0.0f), 6.0f) == vec4(0.0f, 0.0f, 0.0f, 7.0f),
                  "zero direction produced wind");
    const float tiny = std::numeric_limits<float>::denorm_min();
    ok &= require(packWind(vec3(tiny, 0.0f, 0.0f), 1.0f).x == tiny,
                  "representable subnormal wind disappeared");
    return ok;
}

bool checkStoredBoundaryAndScaleMatrix() {
    const float cap = mgfx::math::kMaxAdmittedWindSpeed;
    const std::array<float, 12> values{
        0.0f, std::numeric_limits<float>::denorm_min(),
        std::numeric_limits<float>::min(), 1e-20f, 1e-8f, 0.5f,
        std::nextafter(cap, 0.0f), cap,
        std::nextafter(cap, std::numeric_limits<float>::infinity()),
        1e10f, 1e20f, std::numeric_limits<float>::max(),
    };
    for (const float x : values) {
        for (const float y : values) {
            for (const float speed : {0.0f, 0.5f, 1.0f, 6.0f, 50.0f}) {
                if (!bounded(packWind(vec3(x, -y, y * 0.5f), speed))) {
                    return require(false, "stored-vector scale/boundary matrix exceeded cap");
                }
            }
        }
    }

    // Fixed, bounded direction set catches outward float rounding at many angles.
    // This samples the invariant; it is not an all-input numerical proof.
    std::uint32_t state = 0x12345678u;
    for (int sample = 0; sample < 2048; ++sample) {
        vec3 direction;
        for (int axis = 0; axis < 3; ++axis) {
            state = state * 1664525u + 1013904223u;
            direction[axis] = static_cast<float>(state >> 8) / 8388608.0f - 1.0f;
        }
        if (!bounded(packWind(direction, cap))) {
            return require(false, "stored-vector direction matrix exceeded cap after narrowing");
        }
    }
    return true;
}

}  // namespace

int main() {
    bool ok = checkExtremeFiniteInputs();
    ok &= checkMeaningAndFallbacks();
    ok &= checkStoredBoundaryAndScaleMatrix();
    if (!ok) return 1;
    std::cout << "wind uniform contract: OK\n";
    return 0;
}
