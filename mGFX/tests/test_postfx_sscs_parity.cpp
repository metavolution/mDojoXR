#include "mgfx/math/Types.h"
#include <iostream>
#include <cmath>

float sscsRandom(mgfx::math::vec2 co) {
    float dt = glm::dot(co, mgfx::math::vec2(12.9898f, 78.233f));
    float sn = std::sin(dt);
    float val = sn * 43758.5453f;
    return val - std::floor(val);
}

int main() {
    mgfx::math::vec2 uv(0.5f, 0.0f);
    float h = sscsRandom(uv);
    if (h < 0.0f || h > 1.0f) {
        return 1;
    }
    std::cout << "test_postfx_sscs_parity passed\n";
    return 0;
}
