#include "mgfx/math/Types.h"
#include <iostream>
#include <cmath>

float lumaSort(mgfx::math::vec3 color) {
    return glm::dot(color, mgfx::math::vec3(0.299f, 0.587f, 0.114f));
}

float randSort(mgfx::math::vec2 co) {
    float dt = glm::dot(co, mgfx::math::vec2(12.9898f, 78.233f));
    float sn = std::sin(dt);
    float val = sn * 43758.5453f;
    return val - std::floor(val);
}

int main() {
    mgfx::math::vec2 uv(0.5f, 0.0f);
    float r = randSort(uv);
    mgfx::math::vec3 color(1.0f, 1.0f, 1.0f);
    float l = lumaSort(color);
    if (std::abs(l - 1.0f) > 1e-4) {
        return 1;
    }
    std::cout << "test_postfx_pixelsort_parity passed\n";
    return 0;
}
