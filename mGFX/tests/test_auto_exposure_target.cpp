#include "mgfx/PostProcessFrameIntent.h"
#include "mgfx/pbr/AutoExposureUniformPacker.h"

#include <cstddef>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

mgfx::pbr::AutoExposurePushConstants pack(float target) {
    return mgfx::pbr::packAutoExposurePushConstants(-8.0f, 4.0f, 0.1f, 2.0f,
                                                     std::nullopt, std::nullopt, {}, target);
}
}

int main() try {
    using namespace mgfx;
    using namespace mgfx::pbr;
    static_assert(sizeof(AutoExposurePushConstants) == 32);
    static_assert(offsetof(AutoExposurePushConstants, targetLuminance) == 28);
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const float tiny = std::numeric_limits<float>::denorm_min();
    const float huge = std::numeric_limits<float>::max();

    PostProcessConfig baseline{};
    check(baseline.autoExposureTargetLuminance == 0.18f, "baseline target default");
    check(packAutoExposurePushConstants(-8.0f, 4.0f, 0.1f).targetLuminance == 0.18f,
          "default pack target");
    for (float bad : {0.0f, -0.0f, -1.0f, nan, inf, -inf}) {
        check(pack(bad).targetLuminance == 0.18f, "invalid baseline target fallback");
        PostProcessFrameIntent intent{};
        intent.autoExposureTargetLuminance = bad;
        check(!intent.valid(), "invalid target override accepted");
    }
    for (float value : {tiny, 0.00001f, 0.0001f, 0.18f, 0.5f, 1.0f, 2.0f, huge}) {
        PostProcessFrameIntent intent{};
        intent.autoExposureTargetLuminance = value;
        check(intent.valid(), "finite positive target override refused");
        const float expected = value < 0.0001f ? 0.0001f : value > 1.0f ? 1.0f : value;
        check(pack(value).targetLuminance == expected, "positive target clamp");
    }
    const auto defaultPush = pack(0.18f);
    const auto changedPush = pack(0.42f);
    check(defaultPush.minLogLum == changedPush.minLogLum &&
          defaultPush.inverseLogLumRange == changedPush.inverseLogLumRange &&
          defaultPush.timeDelta == changedPush.timeDelta &&
          defaultPush.adaptationSpeed == changedPush.adaptationSpeed &&
          defaultPush.darkeningSpeed == changedPush.darkeningSpeed &&
          defaultPush.minimumGain == changedPush.minimumGain &&
          defaultPush.maximumGain == changedPush.maximumGain,
          "target must not alter other packed exposure inputs");

    baseline.autoExposureTargetLuminance = 0.3f;
    baseline.exposureCompensationEV = 1.0f;
    PostProcessFrameIntent intent{};
    check(intent.valid() && intent.resolve(baseline).autoExposureTargetLuminance == 0.3f,
          "unset target inherits baseline");
    intent.autoExposureTargetLuminance = 2.0f;
    const auto frozen = intent.resolve(baseline);
    check(intent.valid() && frozen.autoExposureTargetLuminance == 2.0f &&
          baseline.autoExposureTargetLuminance == 0.3f && frozen.exposureCompensationEV == 1.0f,
          "target override changed baseline or EV");
    check(pack(frozen.autoExposureTargetLuminance).targetLuminance == 1.0f,
          "frame target clamps only at pack");
    intent.autoExposureTargetLuminance = 0.05f;
    baseline.autoExposureTargetLuminance = 0.7f;
    check(frozen.autoExposureTargetLuminance == 2.0f &&
          intent.resolve(baseline).autoExposureTargetLuminance == 0.05f,
          "frame snapshot must remain frozen");
    intent.autoExposureTargetLuminance.reset();
    check(intent.resolve(baseline).autoExposureTargetLuminance == 0.7f,
          "unset target must inherit the current baseline");
    baseline.autoExposureTargetLuminance = nan;
    check(validatePostProcessConfig(baseline) && pack(intent.resolve(baseline).autoExposureTargetLuminance).targetLuminance == 0.18f,
          "invalid baseline is sanitized by the packer");
    std::cout << "auto-exposure target host checks passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
