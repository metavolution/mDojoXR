#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>

namespace mgfx::pbr {

// ============================================================================
// Pure, Vulkan-free Auto-Exposure PushConstant packer (Slice 28).
// Guards exposure_histogram.comp and exposure_average.comp against:
//   - Degenerate or inverted log2 luminance windows (maxLogLum <= minLogLum),
//     which would otherwise divide by zero (`1.0f / (maxLogLum - minLogLum)`).
//   - Non-finite (NaN / Inf) log-luminance bounds or frame dt.
//   - Negative or huge frame dt spikes during window resize / hitching.
// ============================================================================

inline constexpr float kDefaultMinLogLum = -8.0f;
inline constexpr float kDefaultMaxLogLum = 4.0f;
inline constexpr float kMinLogLumSpan = 1e-3f;
inline constexpr float kMaxAdaptationTimeDelta = 0.25f;
inline constexpr float kDefaultAutoExposureSpeed = 2.0f;
inline constexpr float kDefaultAutoExposureTargetLuminance = 0.18f;
inline constexpr float kMinAutoExposureTargetLuminance = 0.0001f;
inline constexpr float kMaxAutoExposureTargetLuminance = 1.0f;

// Finite positive normal endpoints preserve positive bounds on GPUs that
// flush subnormal floating-point values to zero.
struct AutoExposureGainRange {
    float minimum = 0.01f;
    float maximum = 64.0f;
};

struct AutoExposurePushConstants {
    float minLogLum;
    float inverseLogLumRange;
    float timeDelta;
    float adaptationSpeed;  // Effective rate for increasing exposure gain.
    float darkeningSpeed;
    float minimumGain;
    float maximumGain;
    float targetLuminance;
};
static_assert(sizeof(AutoExposurePushConstants) == 32,
              "AutoExposurePushConstants must match 32-byte GLSL push_constant layout");
static_assert(offsetof(AutoExposurePushConstants, adaptationSpeed) == 12);
static_assert(offsetof(AutoExposurePushConstants, darkeningSpeed) == 16);
static_assert(offsetof(AutoExposurePushConstants, minimumGain) == 20);
static_assert(offsetof(AutoExposurePushConstants, maximumGain) == 24);
static_assert(offsetof(AutoExposurePushConstants, targetLuminance) == 28);

[[nodiscard]] inline AutoExposurePushConstants packAutoExposurePushConstants(
    float minLogLum, float maxLogLum, float timeDelta,
    float adaptationSpeed = kDefaultAutoExposureSpeed,
    std::optional<float> brightenSpeed = std::nullopt,
    std::optional<float> darkenSpeed = std::nullopt,
    AutoExposureGainRange gainRange = {},
    float targetLuminance = kDefaultAutoExposureTargetLuminance) noexcept {
    AutoExposurePushConstants pc{};
    if (!std::isfinite(minLogLum) || !std::isfinite(maxLogLum)) {
        pc.minLogLum = kDefaultMinLogLum;
        pc.inverseLogLumRange = 1.0f / (kDefaultMaxLogLum - kDefaultMinLogLum);
    } else {
        pc.minLogLum = minLogLum;
        const float span = maxLogLum - minLogLum;
        const float safeSpan = (std::isfinite(span) && span >= kMinLogLumSpan)
            ? span
            : kMinLogLumSpan;
        pc.inverseLogLumRange = 1.0f / safeSpan;
    }

    if (!std::isfinite(timeDelta) || timeDelta < 0.0f) {
        pc.timeDelta = 0.0f;
    } else {
        pc.timeDelta = std::min(timeDelta, kMaxAdaptationTimeDelta);
    }
    const float commonSpeed = std::isfinite(adaptationSpeed)
        ? std::max(adaptationSpeed, 0.0f) : kDefaultAutoExposureSpeed;
    const auto resolveSpeed = [commonSpeed](std::optional<float> rate) noexcept {
        return rate && std::isfinite(*rate) ? std::max(*rate, 0.0f) : commonSpeed;
    };
    pc.adaptationSpeed = resolveSpeed(brightenSpeed);
    pc.darkeningSpeed = resolveSpeed(darkenSpeed);
    if (!std::isfinite(gainRange.minimum) || !std::isfinite(gainRange.maximum) ||
        gainRange.minimum < std::numeric_limits<float>::min() ||
        gainRange.minimum > gainRange.maximum) {
        gainRange = {};
    }
    pc.minimumGain = gainRange.minimum;
    pc.maximumGain = gainRange.maximum;
    pc.targetLuminance = std::isfinite(targetLuminance) && targetLuminance > 0.0f
        ? std::clamp(targetLuminance, kMinAutoExposureTargetLuminance, kMaxAutoExposureTargetLuminance)
        : kDefaultAutoExposureTargetLuminance;
    return pc;
}

inline void computeAutoExposureHistogramGroups(
    std::uint32_t width, std::uint32_t height,
    std::uint32_t& outGroupsX, std::uint32_t& outGroupsY) noexcept {
    outGroupsX = (width + 15u) / 16u;
    outGroupsY = (height + 15u) / 16u;
}

} // namespace mgfx::pbr
