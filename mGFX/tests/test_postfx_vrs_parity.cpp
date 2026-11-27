#include "mgfx/math/Types.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>

// CPU mirror of shaders/vrs.comp — must stay 1:1 with the GLSL.
// Pins the deterministic pieces of the VRS pass: NaN/HDR sanitization,
// the luma weight, HDR block contrast (minLuma = 65504.0), and the
// screen-space-variance -> Vulkan shading-rate quantization.

mgfx::math::vec3 vrsSanitizeColor(mgfx::math::vec3 c) {
    if (!std::isfinite(c.x) || !std::isfinite(c.y) || !std::isfinite(c.z)) {
        return mgfx::math::vec3(0.0f);
    }
    return glm::clamp(c, mgfx::math::vec3(0.0f), mgfx::math::vec3(65504.0f));
}

float vrsRgb2Luma(mgfx::math::vec3 color) {
    return glm::dot(vrsSanitizeColor(color), mgfx::math::vec3(0.299f, 0.587f, 0.114f));
}

float vrsBlockLumaContrast(const std::array<mgfx::math::vec3, 16>& samples) {
    float minLuma = 65504.0f;
    float maxLuma = 0.0f;
    for (const auto& s : samples) {
        const float luma = vrsRgb2Luma(s);
        minLuma = std::min(minLuma, luma);
        maxLuma = std::max(maxLuma, luma);
    }
    return std::max(0.0f, maxLuma - minLuma);
}

// Vulkan KHR_fragment_shading_rate codes used by vrs.comp: 0 = 1x1, 4 = 2x2, 9 = 4x4.
unsigned vrsClassifyRate(float lumaContrast, float maxVelSq) {
    unsigned rate = 0u; // 1x1
    if (lumaContrast < 0.05f || maxVelSq > 0.01f) {
        rate = 9u; // 4x4
    } else if (lumaContrast < 0.15f || maxVelSq > 0.001f) {
        rate = 4u; // 2x2
    }
    return rate;
}

int main() {
    // rgb2luma: white -> 1.0, black -> 0.0, in-gamut colour stays in [0,1].
    if (std::abs(vrsRgb2Luma(mgfx::math::vec3(1.0f)) - 1.0f) > 1e-5f) return 1;
    if (std::abs(vrsRgb2Luma(mgfx::math::vec3(0.0f)) - 0.0f) > 1e-5f) return 2;
    float g = vrsRgb2Luma(mgfx::math::vec3(0.25f, 0.5f, 0.75f));
    if (g < 0.0f || g > 1.0f) return 3;

    // Rate encoding must emit only the valid code set and follow the branch order.
    if (vrsClassifyRate(0.00f, 0.0f)  != 9u) return 4; // flat + still  -> coarsest
    if (vrsClassifyRate(0.10f, 0.0f)  != 4u) return 5; // mid contrast  -> 2x2
    if (vrsClassifyRate(0.20f, 0.0f)  != 0u) return 6; // high contrast -> finest
    if (vrsClassifyRate(0.20f, 0.02f) != 9u) return 7; // high motion overrides -> coarsest

    // Monotonic: a finer-detail input must never select a coarser rate than a
    // flatter input (higher contrast -> equal-or-finer rate, i.e. lower code).
    if (vrsClassifyRate(0.20f, 0.0f) > vrsClassifyRate(0.10f, 0.0f)) return 8;
    if (vrsClassifyRate(0.10f, 0.0f) > vrsClassifyRate(0.00f, 0.0f)) return 9;

    // Bright HDR (>1.0) contrast must preserve edge contrast instead of clamping minLuma to 1.0.
    std::array<mgfx::math::vec3, 16> hdrBlock{};
    hdrBlock.fill(mgfx::math::vec3(2.0f));
    hdrBlock[0] = mgfx::math::vec3(2.5f);
    const float hdrContrast = vrsBlockLumaContrast(hdrBlock);
    if (std::abs(hdrContrast - 0.5f) > 1e-4f) return 10;
    if (vrsClassifyRate(hdrContrast, 0.0f) != 0u) return 11;

    // Non-finite color sample must sanitize cleanly to 0.0.
    const float nanVal = std::numeric_limits<float>::quiet_NaN();
    if (vrsRgb2Luma(mgfx::math::vec3(nanVal, 1.0f, 1.0f)) != 0.0f) return 12;

    std::cout << "test_postfx_vrs_parity passed\n";
    return 0;
}
