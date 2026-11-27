// Executes shader-derived scalar code under a deterministic barrier schedule.
// This models 256 lanes and barriers; it does not test GPU synchronization.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <optional>
#include <string_view>
#include <cstddef>
#include "mgfx/pbr/AutoExposureUniformPacker.h"

using uint = std::uint32_t;
std::array<uint, 256> bins{};
float currentExposure = 1.0f;
using Push = mgfx::pbr::AutoExposurePushConstants;
static_assert(sizeof(Push) == 32);
static_assert(offsetof(Push, minLogLum) == 0);
static_assert(offsetof(Push, inverseLogLumRange) == 4);
static_assert(offsetof(Push, timeDelta) == 8);
static_assert(offsetof(Push, adaptationSpeed) == 12);
static_assert(offsetof(Push, darkeningSpeed) == 16);
static_assert(offsetof(Push, minimumGain) == 20);
static_assert(offsetof(Push, maximumGain) == 24);
static_assert(offsetof(Push, targetLuminance) == 28);
Push options(float dt = 0.25f, float speed = 2.0f,
             std::optional<float> bright = std::nullopt,
             std::optional<float> dark = std::nullopt,
             mgfx::pbr::AutoExposureGainRange range = {},
             float target = mgfx::pbr::kDefaultAutoExposureTargetLuminance) {
    return mgfx::pbr::packAutoExposurePushConstants(-8.0f, 4.0f, dt, speed, bright, dark, range, target);
}
Push pc = options();
using std::clamp;
using std::exp;
using std::exp2;
using std::isinf;
using std::isnan;
using std::max;

#include "exposure_shader.inc"

using Histogram = std::array<uint, 256>;

[[noreturn]] void fail(const char* label, double got, double expected) {
    std::cerr << label << ": got " << got << ", expected " << expected << '\n';
    std::exit(1);
}

void near(const char* label, double got, double expected, double tolerance) {
    if (!std::isfinite(got) || std::abs(got - expected) > tolerance * std::max(1.0, std::abs(expected))) {
        fail(label, got, expected);
    }
}

double expectedMean(const Histogram& histogram) {
    double count = 0.0;
    double weighted = 0.0;
    for (std::size_t i = 0; i < histogram.size(); ++i) {
        count += static_cast<double>(histogram[i]);
        weighted += static_cast<double>(histogram[i]) * static_cast<double>(i);
    }
    return weighted / count;
}

double expectedExposure(double mean, float history, Push options) {
    const double logLum = (mean / 255.0) / static_cast<double>(options.inverseLogLumRange)
                        + static_cast<double>(options.minLogLum);
    const double luminance = std::exp2(logLum);
    const double target = std::clamp(static_cast<double>(options.targetLuminance) / std::max(luminance, 0.0001),
                                     static_cast<double>(options.minimumGain),
                                     static_cast<double>(options.maximumGain));
    const double prior = static_cast<double>(history);
    const double speed = target > prior ? options.adaptationSpeed : options.darkeningSpeed;
    if (speed == 0.0 && history > 0.0f && std::isfinite(history)) {
        return prior;
    }
    const double value = !(history > 0.0f) || !std::isfinite(history)
        ? target
        : prior + (target - prior) * std::clamp(1.0 - std::exp(-std::max(static_cast<double>(options.timeDelta), 0.0) * speed), 0.0, 1.0);
    return std::clamp(value, static_cast<double>(options.minimumGain),
                      static_cast<double>(options.maximumGain));
}

void nonempty(const char* label, const Histogram& histogram, float history, Push settings = options()) {
    bins = histogram;
    currentExposure = history;
    pc = settings;
    shaderMain();
    const double mean = expectedMean(histogram);
    near(label, static_cast<double>(sharedWeightedBins[0]) / static_cast<double>(sharedCounts[0]), mean, 2e-6);
    near(label, currentExposure, expectedExposure(mean, history, settings), 2e-5);
    if (!std::all_of(bins.begin(), bins.end(), [](uint count) { return count == 0; })) {
        fail("histogram-clear", 1, 0);
    }
    if (!std::isfinite(currentExposure)) fail("finite-output", currentExposure, 1);
}

void arithmeticCases() {
    Histogram histogram{};
    histogram[255] = 18'000'000u;
    nonempty("arithmetic-product", histogram, 0.0f);
    histogram = {};
    histogram[0] = 4'000'000'000u;
    histogram[128] = 3'000'000'000u;
    histogram[255] = 2'000'000'000u;
    nonempty("arithmetic-sum", histogram, 1.25f);
    histogram.fill(std::numeric_limits<uint>::max());
    nonempty("arithmetic-all-max", histogram, 0.0f);
    histogram = {};
    histogram[0] = 23u;
    nonempty("nonempty-bin-zero", histogram, 0.0f);
    nonempty("nonempty-valid-history", histogram, 2.0f);
    nonempty("nonempty-nan-history", histogram, std::numeric_limits<float>::quiet_NaN());
    nonempty("nonempty-inf-history", histogram, std::numeric_limits<float>::infinity());
    nonempty("nonempty-negative-history", histogram, -1.0f);
    Push settings = options();
    settings.timeDelta = -1.0f;
    nonempty("negative-delta", histogram, 2.0f, settings);
    settings.minLogLum = -30.0f;
    nonempty("maximum-target-clamp", histogram, 0.0f, settings);
    settings.minLogLum = 30.0f;
    nonempty("minimum-target-clamp", histogram, 0.0f, settings);
    nonempty("current-clamp", histogram, 1000.0f, settings);
}

void emptyCases() {
    for (float initial : {2.75f, 0.0f, -1.0f, std::numeric_limits<float>::quiet_NaN(),
                          std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity()}) {
        bins.fill(0);
        currentExposure = initial;
        pc = options();
        shaderMain();
        const float expected = initial > 0.0f && std::isfinite(initial) ? initial : 1.0f;
        near("empty-history", currentExposure, expected, 0.0);
    }
}

void speedCases() {
    using mgfx::pbr::packAutoExposurePushConstants;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    near("packer-default-speed", packAutoExposurePushConstants(-8.0f, 4.0f, 0.1f).adaptationSpeed, 2.0, 0.0);
    near("packer-default-dark", packAutoExposurePushConstants(-8.0f, 4.0f, 0.1f).darkeningSpeed, 2.0, 0.0);
    for (float invalid : {nan, inf, -inf}) {
        near("packer-invalid-speed", options(0.1f, invalid).adaptationSpeed, 2.0, 0.0);
    }
    near("packer-negative-speed", options(0.1f, -3.0f).adaptationSpeed, 0.0, 0.0);
    near("packer-negative-dark", options(0.1f, -3.0f).darkeningSpeed, 0.0, 0.0);
    for (float invalid : {nan, inf, -inf}) {
        const Push overrides = options(0.1f, 1.25f, invalid, invalid);
        near("packer-invalid-bright-override", overrides.adaptationSpeed, 1.25, 0.0);
        near("packer-invalid-dark-override", overrides.darkeningSpeed, 1.25, 0.0);
        const Push base = options(0.1f, invalid, invalid, invalid);
        near("packer-invalid-base-bright", base.adaptationSpeed, 2.0, 0.0);
        near("packer-invalid-base-dark", base.darkeningSpeed, 2.0, 0.0);
    }
    const Push negative = options(0.1f, 1.25f, -1.0f, -3.0f);
    near("packer-negative-bright-override", negative.adaptationSpeed, 0.0, 0.0);
    near("packer-negative-dark-override", negative.darkeningSpeed, 0.0, 0.0);
    const Push inherited_zero = options(0.1f, -1.0f, nan, inf);
    near("packer-negative-base-bright", inherited_zero.adaptationSpeed, 0.0, 0.0);
    near("packer-negative-base-dark", inherited_zero.darkeningSpeed, 0.0, 0.0);
    near("packer-negative-dt", options(-1.0f, 2.0f).timeDelta, 0.0, 0.0);
    near("packer-nan-dt", options(nan, 2.0f).timeDelta, 0.0, 0.0);
    near("packer-inf-dt", options(inf, 2.0f).timeDelta, 0.0, 0.0);
    near("packer-dt-cap", options(1.0f, 2.0f).timeDelta, 0.25, 0.0);

    Histogram histogram{};
    histogram[180] = 1024;
    for (float speed : {0.0f, 0.1f, 2.0f, 20.0f}) {
        nonempty("speed-warm", histogram, 3.0f, options(0.2f, speed));
        nonempty("speed-cold", histogram, 0.0f, options(0.2f, speed));
        bins.fill(0);
        pc = options(0.2f, speed);
        currentExposure = 3.0f;
        shaderMain();
        near("speed-empty-warm", currentExposure, 3.0, 0.0);
        currentExposure = 0.0f;
        shaderMain();
        near("speed-empty-cold", currentExposure, 1.0, 0.0);
    }
    nonempty("zero-speed-freezes", histogram, 3.0f, options(0.2f, 0.0f));
    near("zero-speed-freezes", currentExposure, 3.0, 0.0);
    nonempty("zero-speed-freezes-outside-range", histogram, 1000.0f, options(0.2f, 0.0f));
    near("zero-speed-freezes-outside-range", currentExposure, 1000.0, 0.0);
    nonempty("partition-whole", histogram, 3.0f, options(0.2f, 2.0f));
    const float whole = currentExposure;
    nonempty("partition-first", histogram, 3.0f, options(0.1f, 2.0f));
    const float first = currentExposure;
    nonempty("partition-second", histogram, first, options(0.1f, 2.0f));
    near("partitioned-time", currentExposure, whole, 2e-6);
}

void directionCases() {
    Histogram dim{};
    dim[0] = 1024;
    Histogram bright{};
    bright[255] = 1024;
    const Push asymmetric = options(0.2f, 2.0f, 0.1f, 8.0f);
    nonempty("direction-bright", dim, 2.0f, asymmetric);
    const float slow_bright = currentExposure;
    nonempty("direction-same-histogram-dark", dim, 60.0f, asymmetric);
    if (!(currentExposure < 60.0f)) fail("direction-same-histogram-dark", currentExposure, 59.0);
    nonempty("direction-dark", bright, 2.0f, asymmetric);
    const float fast_dark = currentExposure;
    const Push swapped = options(0.2f, 2.0f, 8.0f, 0.1f);
    nonempty("direction-swapped-bright", dim, 2.0f, swapped);
    if (!(currentExposure > slow_bright)) fail("direction-swapped-bright-order", currentExposure, slow_bright);
    nonempty("direction-swapped-dark", bright, 2.0f, swapped);
    if (!(currentExposure > fast_dark)) fail("direction-swapped-dark-order", currentExposure, fast_dark);

    nonempty("zero-bright-selected", dim, 2.0f, options(0.2f, 2.0f, 0.0f, 8.0f));
    near("zero-bright-selected", currentExposure, 2.0, 0.0);
    nonempty("zero-bright-other", bright, 2.0f, options(0.2f, 2.0f, 0.0f, 8.0f));
    if (!(currentExposure < 2.0f)) fail("zero-bright-other", currentExposure, 1.0);
    nonempty("zero-dark-selected", bright, 2.0f, options(0.2f, 2.0f, 8.0f, 0.0f));
    near("zero-dark-selected", currentExposure, 2.0, 0.0);
    nonempty("zero-dark-other", dim, 2.0f, options(0.2f, 2.0f, 8.0f, 0.0f));
    if (!(currentExposure > 2.0f)) fail("zero-dark-other", currentExposure, 3.0);
    nonempty("zero-selected-outside-clamp", bright, 1000.0f, options(0.2f, 2.0f, 8.0f, 0.0f));
    near("zero-selected-outside-clamp", currentExposure, 1000.0, 0.0);
    nonempty("direction-cold", dim, 0.0f, options(0.2f, 2.0f, 0.0f, 0.0f));
    const float cold_target = currentExposure;
    nonempty("direction-equal-target", dim, cold_target, asymmetric);
    near("direction-equal-target", currentExposure, cold_target, 0.0);

    nonempty("legacy-omitted", dim, 2.0f, options(0.2f, 2.0f));
    const float legacy = currentExposure;
    nonempty("legacy-explicit", dim, 2.0f, options(0.2f, 2.0f, 2.0f, 2.0f));
    near("legacy-omitted-exact", currentExposure, legacy, 0.0);
    bins.fill(0);
    currentExposure = 4.0f;
    pc = asymmetric;
    shaderMain();
    near("direction-empty", currentExposure, 4.0, 0.0);
}

void gainCases() {
    using mgfx::pbr::AutoExposureGainRange;
    Histogram dim{};
    dim[0] = 1024;
    Histogram bright{};
    bright[255] = 1024;
    const Push custom = options(0.2f, 2.0f, {}, {}, {0.5f, 3.0f});
    nonempty("gain-cold-upper", dim, 0.0f, custom);
    near("gain-cold-upper", currentExposure, 3.0, 0.0);
    nonempty("gain-cold-lower", bright, 0.0f, custom);
    near("gain-cold-lower", currentExposure, 0.5, 0.0);
    nonempty("gain-warm-upper", dim, 2.0f, custom);
    if (!(currentExposure > 2.0f && currentExposure < 3.0f)) fail("gain-warm-upper", currentExposure, 2.5);
    nonempty("gain-warm-lower", bright, 2.0f, custom);
    if (!(currentExposure > 0.5f && currentExposure < 2.0f)) fail("gain-warm-lower", currentExposure, 1.0);
    nonempty("gain-active-history-upper", dim, 1000.0f, custom);
    near("gain-active-history-upper", currentExposure, 3.0, 0.0);
    nonempty("gain-active-history-lower", bright, 0.001f, custom);
    near("gain-active-history-lower", currentExposure, 0.5, 0.0);
    nonempty("gain-zero-delta-clamps", bright, 1000.0f, options(0.0f, 2.0f, {}, {}, {0.5f, 3.0f}));
    near("gain-zero-delta-clamps", currentExposure, 3.0, 0.0);
    const Push equal = options(0.2f, 2.0f, {}, {}, {1.5f, 1.5f});
    near("gain-equal-min", equal.minimumGain, 1.5, 0.0);
    near("gain-equal-max", equal.maximumGain, 1.5, 0.0);
    nonempty("gain-equal-cold", dim, 0.0f, equal);
    near("gain-equal-cold", currentExposure, 1.5, 0.0);
    nonempty("gain-equal-warm", bright, 4.0f, equal);
    near("gain-equal-warm", currentExposure, 1.5, 0.0);

    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const float subnormal = std::numeric_limits<float>::denorm_min();
    for (const AutoExposureGainRange invalid : {AutoExposureGainRange{3.0f, 0.5f},
            {0.0f, 3.0f}, {-1.0f, 3.0f}, {0.5f, 0.0f}, {0.5f, -1.0f},
            {nan, 3.0f}, {0.5f, nan}, {inf, 3.0f}, {0.5f, inf},
            {-inf, 3.0f}, {0.5f, -inf}, {subnormal, 3.0f}, {subnormal, subnormal}}) {
        const Push fallback = options(0.2f, 2.0f, {}, {}, invalid);
        near("gain-invalid-min", fallback.minimumGain, 0.01f, 0.0);
        near("gain-invalid-max", fallback.maximumGain, 64.0, 0.0);
    }
    const Push defaults = options();
    near("gain-default-min", defaults.minimumGain, 0.01f, 0.0);
    near("gain-default-max", defaults.maximumGain, 64.0, 0.0);
    const float min_normal = std::numeric_limits<float>::min();
    const Push normal_endpoint = options(0.2f, 2.0f, {}, {}, {min_normal, min_normal});
    near("gain-min-normal-lower", normal_endpoint.minimumGain, min_normal, 0.0);
    near("gain-min-normal-upper", normal_endpoint.maximumGain, min_normal, 0.0);
    nonempty("gain-default-legacy", dim, 2.0f, options(0.2f));
    const float original = currentExposure;
    nonempty("gain-explicit-default", dim, 2.0f, options(0.2f, 2.0f, {}, {}, {0.01f, 64.0f}));
    near("gain-default-exact", currentExposure, original, 0.0);

    nonempty("gain-zero-speed-held", bright, 1000.0f, options(0.2f, 2.0f, 1.0f, 0.0f, {0.5f, 3.0f}));
    near("gain-zero-speed-held", currentExposure, 1000.0, 0.0);
    bins.fill(0);
    pc = custom;
    currentExposure = 1000.0f;
    shaderMain();
    near("gain-empty-held", currentExposure, 1000.0, 0.0);
    currentExposure = 0.0f;
    pc = options(0.2f, 2.0f, {}, {}, {2.0f, 3.0f});
    shaderMain();
    near("gain-empty-neutral", currentExposure, 1.0, 0.0);
}

void targetCases() {
    using namespace mgfx::pbr;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const auto pack = [](float target) { return options(0.2f, 2.0f, 0.5f, 4.0f, {}, target); };
    near("target-default", packAutoExposurePushConstants(-8.0f, 4.0f, 0.2f).targetLuminance,
         kDefaultAutoExposureTargetLuminance, 0.0);
    for (float invalid : {0.0f, -0.0f, -1.0f, nan, inf, -inf})
        near("target-invalid", pack(invalid).targetLuminance, kDefaultAutoExposureTargetLuminance, 0.0);
    for (float small : {std::numeric_limits<float>::denorm_min(), 0.00001f, kMinAutoExposureTargetLuminance})
        near("target-minimum", pack(small).targetLuminance, kMinAutoExposureTargetLuminance, 0.0);
    for (float large : {kMaxAutoExposureTargetLuminance, 2.0f, std::numeric_limits<float>::max()})
        near("target-maximum", pack(large).targetLuminance, kMaxAutoExposureTargetLuminance, 0.0);

    Histogram histogram{}; histogram[170] = 1024;
    const auto half = pack(0.09f), twice = pack(0.36f);
    nonempty("target-half-cold", histogram, 0.0f, half);
    const float halfCold = currentExposure;
    nonempty("target-double-cold", histogram, 0.0f, twice);
    near("target-cold-ratio", currentExposure, static_cast<double>(halfCold) * 4.0, 2e-6);
    nonempty("target-half-warm-dark", histogram, 0.2f, half);
    if (!(currentExposure < 0.2f)) fail("target-half-warm-dark", currentExposure, 0.1);
    nonempty("target-double-warm-bright", histogram, 0.2f, twice);
    if (!(currentExposure > 0.2f)) fail("target-double-warm-bright", currentExposure, 0.3);
    nonempty("target-zero-speed", histogram, 0.2f, options(0.2f, 0.0f, {}, {}, {}, 0.36f));
    near("target-zero-speed", currentExposure, 0.2f, 0.0);
    bins.fill(0); currentExposure = 0.2f; pc = twice; shaderMain();
    near("target-empty-history", currentExposure, 0.2f, 0.0);
    currentExposure = 0.0f; shaderMain();
    near("target-empty-cold", currentExposure, 1.0, 0.0);
    nonempty("target-default-omitted", histogram, 0.2f, options());
    const float omitted = currentExposure;
    nonempty("target-default-explicit", histogram, 0.2f, options(0.25f, 2.0f, {}, {}, {}, 0.18f));
    near("target-default-exact", currentExposure, omitted, 0.0);
}

int main(int argc, char** argv) {
    const std::string_view selected = argc > 1 ? argv[1] : "all";
    if (selected == "all" || selected == "arithmetic") arithmeticCases();
    if (selected == "all" || selected == "empty") emptyCases();
    if (selected == "all" || selected == "speed") speedCases();
    if (selected == "all" || selected == "direction") directionCases();
    if (selected == "all" || selected == "gain") gainCases();
    if (selected == "all" || selected == "target") targetCases();
    if (selected != "all" && selected != "arithmetic" && selected != "empty" && selected != "speed" && selected != "direction" && selected != "gain" && selected != "target") return 2;
    std::cout << "exposure reduction " << selected << " passed\n";
}
