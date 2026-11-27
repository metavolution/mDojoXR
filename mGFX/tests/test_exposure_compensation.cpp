#include "mgfx/PostProcessFrameIntent.h"
#include "mgfx/pbr/PostProcessUniformPacker.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

float expected(float base, float stops) {
    const long double safeBase = std::isfinite(base) && base >= 0.0f ? base : 1.0L;
    const long double safeStops = std::isfinite(stops)
        ? std::clamp(static_cast<long double>(stops), -24.0L, 24.0L) : 0.0L;
    const long double value = safeBase * std::exp2(safeStops);
    return static_cast<float>(std::min(value, static_cast<long double>(std::numeric_limits<float>::max())));
}

void closeToOracle(float actual, float reference) {
    check(std::isfinite(actual) && actual >= 0.0f, "nonfinite or negative packed exposure");
    const auto a = std::bit_cast<std::uint32_t>(actual);
    const auto b = std::bit_cast<std::uint32_t>(reference);
    check(a > b ? a - b <= 2 : b - a <= 2, "exposure differs from long-double oracle");
}
}

int main() try {
    using namespace mgfx;
    const RenderQuality quality{};
    const float max = std::numeric_limits<float>::max();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    PostProcessConfig config{};
    check(config.exposureCompensationEV == 0.0f, "default EV must be neutral");
    for (float base : {0.0f, -0.0f, 1.0f, 0.125f, max, std::numeric_limits<float>::denorm_min(), -1.0f, nan, inf, -inf}) {
        config.exposure = base;
        const float legacy = std::isfinite(base) && base >= 0.0f ? base : 1.0f;
        config.exposureCompensationEV = 0.0f;
        check(std::bit_cast<std::uint32_t>(pbr::packPostProcessPushConstants(quality, config, 0).exposure) ==
              std::bit_cast<std::uint32_t>(legacy), "neutral EV changed legacy exposure bits");
    }
    for (float base : {0.0f, std::numeric_limits<float>::denorm_min(), 0.125f, 1.0f, 3.25f, max}) {
        for (float stops : {-100.0f, -24.0f, -1.0f, -0.5f, 0.5f, 1.0f, 24.0f, 100.0f}) {
            config.exposure = base; config.exposureCompensationEV = stops;
            closeToOracle(pbr::packPostProcessPushConstants(quality, config, 0).exposure, expected(base, stops));
        }
    }
    config.exposure = 1.0f;
    for (float base : {-1.0f, nan, inf, -inf}) {
        config.exposure = base; config.exposureCompensationEV = 1.0f;
        check(pbr::packPostProcessPushConstants(quality, config, 0).exposure == 2.0f,
              "invalid base must fall back before compensation");
    }
    config.exposure = 1.0f;
    for (float stops : {nan, inf, -inf}) {
        config.exposureCompensationEV = stops;
        check(validatePostProcessConfig(config), "baseline permits nonfinite EV for packer fallback");
        check(pbr::packPostProcessPushConstants(quality, config, 0).exposure == 1.0f,
              "nonfinite baseline EV must be neutral");
        PostProcessFrameIntent invalid{}; invalid.exposureCompensationEV = stops;
        check(!invalid.valid(), "nonfinite frame EV must be refused");
    }
    config.exposure = max; config.exposureCompensationEV = 1.0f;
    check(pbr::packPostProcessPushConstants(quality, config, 0).exposure == max, "overflow must saturate");
    config.exposure = 0.0f; config.exposureCompensationEV = 24.0f;
    check(pbr::packPostProcessPushConstants(quality, config, 0).exposure == 0.0f, "zero exposure must remain zero");

    config.exposure = 2.0f; config.exposureCompensationEV = 1.0f;
    PostProcessFrameIntent intent{};
    check(intent.valid() && intent.resolve(config).exposureCompensationEV == 1.0f, "empty intent must inherit EV");
    intent.exposureCompensationEV = 0.0f;
    auto frame = intent.resolve(config);
    check(intent.valid() && frame.exposureCompensationEV == 0.0f && config.exposureCompensationEV == 1.0f,
          "explicit zero must override without changing baseline");
    check(pbr::packPostProcessPushConstants(quality, frame, 0).exposure == 2.0f, "zero override must restore base");
    intent.exposureCompensationEV = -1.0f;
    const auto frozen = intent.resolve(config);
    const auto frozenPush = pbr::packPostProcessPushConstants(quality, frozen, 0);
    intent.exposureCompensationEV = 2.0f; config.exposure = 8.0f; config.exposureCompensationEV = 4.0f;
    check(frozen.exposureCompensationEV == -1.0f && frozen.exposure == 2.0f && frozenPush.exposure == 1.0f &&
          pbr::packPostProcessPushConstants(quality, frozen, 0).exposure == frozenPush.exposure,
          "frame snapshot must remain frozen after later changes");
    std::cout << "exposure compensation host checks passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n'; return 1;
}
