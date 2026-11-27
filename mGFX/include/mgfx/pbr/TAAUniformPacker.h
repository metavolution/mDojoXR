#pragma once

#include "mgfx/math/Types.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace mgfx::pbr {

// ============================================================================
// Pure, Vulkan-free TAA parameter & sample sanitizer (Slice 28).
// Prevents non-finite or out-of-range HDR samples (above FP16 max 65504.0)
// from poisoning the 3x3 YCoCg variance clip box or the persistent ping-pong
// R16G16B16A16_SFLOAT history buffer across frames.
// ============================================================================

inline constexpr float kDefaultTAAHistoryBlend = 0.9f;
inline constexpr float kDefaultTAAVarianceClipGamma = 1.25f;
inline constexpr float kMaxTAAChannelRadiance = 65504.0f;

struct TAAPushConstants {
    float historyBlend;
    float varianceClipGamma;
    float invWidth;
    float invHeight;
};
static_assert(sizeof(TAAPushConstants) == 16,
              "TAAPushConstants must remain tightly packed at 16 bytes");

[[nodiscard]] inline float sanitizeTAAChannel(float v) noexcept {
    if (!std::isfinite(v) || v < 0.0f) return 0.0f;
    return std::min(v, kMaxTAAChannelRadiance);
}

[[nodiscard]] inline mgfx::math::vec3 sanitizeTAAColorSample(
    const mgfx::math::vec3& rgb) noexcept {
    return mgfx::math::vec3(
        sanitizeTAAChannel(rgb.x),
        sanitizeTAAChannel(rgb.y),
        sanitizeTAAChannel(rgb.z));
}

[[nodiscard]] inline float computeTAAHistoryBlendFactor(
    float historyU, float historyV,
    float baseBlend = kDefaultTAAHistoryBlend) noexcept {
    if (!std::isfinite(historyU) || !std::isfinite(historyV) ||
        historyU < 0.0f || historyU > 1.0f ||
        historyV < 0.0f || historyV > 1.0f) {
        return 0.0f;
    }
    if (!std::isfinite(baseBlend)) return kDefaultTAAHistoryBlend;
    return std::clamp(baseBlend, 0.0f, 0.99f);
}

[[nodiscard]] inline TAAPushConstants packTAAPushConstants(
    std::uint32_t width, std::uint32_t height,
    float historyBlend = kDefaultTAAHistoryBlend,
    float varianceClipGamma = kDefaultTAAVarianceClipGamma) noexcept {
    TAAPushConstants pc{};
    pc.historyBlend = (!std::isfinite(historyBlend))
        ? kDefaultTAAHistoryBlend
        : std::clamp(historyBlend, 0.0f, 0.99f);
    pc.varianceClipGamma = (!std::isfinite(varianceClipGamma))
        ? kDefaultTAAVarianceClipGamma
        : std::clamp(varianceClipGamma, 0.5f, 4.0f);
    pc.invWidth = (width > 0u) ? (1.0f / static_cast<float>(width)) : 0.0f;
    pc.invHeight = (height > 0u) ? (1.0f / static_cast<float>(height)) : 0.0f;
    return pc;
}

inline void computeTAADispatchGroups(
    std::uint32_t width, std::uint32_t height,
    std::uint32_t& outGroupsX, std::uint32_t& outGroupsY) noexcept {
    outGroupsX = (width + 7u) / 8u;
    outGroupsY = (height + 7u) / 8u;
}

} // namespace mgfx::pbr
