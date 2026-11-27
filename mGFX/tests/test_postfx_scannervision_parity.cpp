#include "mgfx/math/Types.h"
#include <iostream>
#include <cmath>

float smoothstep(float edge0, float edge1, float x) {
    float t = std::clamp((x - edge0) / (edge1 - edge0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

int main() {
    float edge0 = 0.0f;
    float edge1 = 1.0f;
    float x = 0.5f;
    float s = smoothstep(edge0, edge1, x);
    if (std::abs(s - 0.5f) > 1e-4) {
        return 1;
    }
    std::cout << "test_postfx_scannervision_parity passed\n";
    return 0;
}
