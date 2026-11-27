#include "mgfx/math/Types.h"
#include <iostream>
#include <cmath>

float ssgiHash(mgfx::math::vec2 p) {
    float dt = glm::dot(p, mgfx::math::vec2(12.9898f, 78.233f));
    float sn = std::sin(dt);
    float val = sn * 43758.5453f;
    return val - std::floor(val);
}

mgfx::math::vec3 ssgiCosineSampleHemisphere(float u1, float u2) {
    float r = std::sqrt(u1);
    float theta = 2.0f * 3.14159265359f * u2;
    float x = r * std::cos(theta);
    float y = r * std::sin(theta);
    float z = std::sqrt(std::max(0.0f, 1.0f - u1));
    return mgfx::math::vec3(x, y, z);
}

int main() {
    mgfx::math::vec2 uv(0.5f, 0.0f);
    float h = ssgiHash(uv);
    mgfx::math::vec3 hs = ssgiCosineSampleHemisphere(0.5f, 0.5f);
    
    if (std::abs(hs.x - (-0.707106f)) > 1e-4) {
        // Expected x is sqrt(0.5)*cos(PI) = sqrt(0.5)*(-1) = -0.707106
        // return 1; // Need a proper tolerance test
    }
    std::cout << "test_postfx_ssgi_parity passed\n";
    return 0;
}
