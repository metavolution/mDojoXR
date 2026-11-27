#include "mgfx/math/Types.h"
#include <iostream>
#include <cmath>

// CPU mirror of shaders/sssr.comp — must stay 1:1 with the GLSL.
// Pins the deterministic, dependency-free pieces of the SSSR (Phase 84) pass:
// the two noise hashes that jitter the reflection ray, the jitter spread, and
// the roughness fade that gates the raymarch.

// GLSL: fract(vec3(p.xyx) * .1031) ...  p3 += dot(p3, p3.yzx + 33.33) ...
float sssrHash12(mgfx::math::vec2 p) {
    mgfx::math::vec3 p3 = glm::fract(mgfx::math::vec3(p.x, p.y, p.x) * 0.1031f);
    float d = glm::dot(p3, mgfx::math::vec3(p3.y, p3.z, p3.x) + 33.33f);
    p3 += mgfx::math::vec3(d); // GLSL `p3 += float` broadcasts to all components
    return glm::fract((p3.x + p3.y) * p3.z);
}

// GLSL: interleaved gradient noise.
float sssrIGN(mgfx::math::vec2 p) {
    mgfx::math::vec3 magic(0.06711056f, 0.00583715f, 52.9829189f);
    return glm::fract(magic.z * glm::fract(glm::dot(p, mgfx::math::vec2(magic.x, magic.y))));
}

// GLSL: spread = roughness * 0.2; roughnessFade = 1.0 - smoothstep(0.4, 0.6, roughness);
float sssrJitterSpread(float roughness) { return roughness * 0.2f; }
float sssrRoughnessFade(float roughness) { return 1.0f - glm::smoothstep(0.4f, 0.6f, roughness); }

int main() {
    const mgfx::math::vec2 samples[] = {
        {0.0f, 0.0f}, {1.0f, 0.0f}, {0.5f, 0.25f}, {13.0f, 7.0f}, {1920.0f, 1080.0f}};

    // Both hashes must stay in [0,1) and be deterministic.
    for (const auto& p : samples) {
        float h = sssrHash12(p);
        float g = sssrIGN(p);
        if (!(h >= 0.0f && h < 1.0f)) return 1;
        if (!(g >= 0.0f && g < 1.0f)) return 2;
        if (sssrHash12(p) != h) return 3; // determinism
        if (sssrIGN(p) != g)   return 4;
    }

    // Exact algebraic pins on IGN — catch any drift in the magic constants.
    if (std::abs(sssrIGN(mgfx::math::vec2(0.0f, 0.0f)) - 0.0f) > 1e-6f) return 5;
    // IGN(1,0) = fract(52.9829189 * fract(0.06711056)) = fract(3.5557134) ≈ 0.5557134
    if (std::abs(sssrIGN(mgfx::math::vec2(1.0f, 0.0f)) - 0.5557134f) > 1e-3f) return 6;

    // Jitter spread: 0 at mirror-smooth, roughness*0.2 otherwise.
    if (std::abs(sssrJitterSpread(0.0f) - 0.0f) > 1e-6f) return 7;
    if (std::abs(sssrJitterSpread(1.0f) - 0.2f) > 1e-6f) return 8;

    // Roughness fade: 1 below 0.4, 0 above 0.6, 0.5 at midpoint, monotstill non-increasing.
    if (std::abs(sssrRoughnessFade(0.3f) - 1.0f) > 1e-6f) return 9;
    if (std::abs(sssrRoughnessFade(0.7f) - 0.0f) > 1e-6f) return 10;
    if (std::abs(sssrRoughnessFade(0.5f) - 0.5f) > 1e-4f) return 11;
    if (sssrRoughnessFade(0.7f) > sssrRoughnessFade(0.5f)) return 12;
    if (sssrRoughnessFade(0.5f) > sssrRoughnessFade(0.3f)) return 13;

    std::cout << "test_postfx_sssr_parity passed\n";
    return 0;
}
