#pragma once

// BloomUniformPacker.h — Pure, NaN-safe push-constant and mip-extent packers
// for BloomPass (bright-pass extract, 13-tap Jiménez downsample, and 9-tap
// tent upsample).
//
// Architectural Contract:
//   - Zero Vulkan device/handle dependencies; directly unit-testable on the CPU.
//   - Sanitizes zero dimensions and non-finite (NaN / Inf) threshold/intensity
//     inputs so bloom mip passes never inject NaN fireflies into the HDR buffer.

#include "mgfx/math/Types.h"
#include "mgfx/pbr/RenderSchema.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>

namespace mgfx::pbr {

struct BloomMipExtent {
    std::uint32_t width = 1u;
    std::uint32_t height = 1u;
};

struct BloomMipChainPlan {
    BloomMipExtent baseExtent{1u, 1u};
    std::uint32_t mipCount = 1u;
    std::array<BloomMipExtent, kMaxBloomMips> mips{};
};

[[nodiscard]] inline constexpr BloomMipChainPlan computeBloomMipChainPlan(
    std::uint32_t hdrWidth,
    std::uint32_t hdrHeight,
    std::uint32_t requestedMipCount = kMaxBloomMips) noexcept {
    BloomMipChainPlan plan{};
    plan.baseExtent = BloomMipExtent{
        .width = std::max(1u, hdrWidth / 2u),
        .height = std::max(1u, hdrHeight / 2u),
    };
    const std::uint32_t extentMipLimit = static_cast<std::uint32_t>(
        std::bit_width(std::max(plan.baseExtent.width, plan.baseExtent.height)));
    plan.mipCount = std::min(
        std::clamp(requestedMipCount, 1u, kMaxBloomMips),
        std::max(1u, extentMipLimit));

    std::uint32_t w = plan.baseExtent.width;
    std::uint32_t h = plan.baseExtent.height;
    for (std::uint32_t i = 0; i < plan.mipCount; ++i) {
        plan.mips[i] = BloomMipExtent{w, h};
        w = std::max(1u, w / 2u);
        h = std::max(1u, h / 2u);
    }
    return plan;
}

[[nodiscard]] inline math::vec2 computeSafeBloomTexelSize(
    std::uint32_t width, std::uint32_t height) noexcept {
    const float safeW = static_cast<float>(std::max<std::uint32_t>(1u, width));
    const float safeH = static_cast<float>(std::max<std::uint32_t>(1u, height));
    return math::vec2(1.0f / safeW, 1.0f / safeH);
}

[[nodiscard]] inline BloomPushConstantBlock packBloomExtractPushConstants(
    std::uint32_t srcWidth,
    std::uint32_t srcHeight,
    float thresholdKnee) noexcept {
    const float safeThreshold =
        (std::isfinite(thresholdKnee) && thresholdKnee >= 0.0f)
            ? thresholdKnee
            : 1.0f;
    return BloomPushConstantBlock{
        .srcTexelSize  = computeSafeBloomTexelSize(srcWidth, srcHeight),
        .thresholdKnee = safeThreshold,
        .intensity     = 1.0f,
        .passId        = kBloomPassExtract,
        ._pad0         = 0,
        ._pad1         = 0,
        ._pad2         = 0,
    };
}

[[nodiscard]] inline BloomPushConstantBlock packBloomDownsamplePushConstants(
    std::uint32_t srcWidth,
    std::uint32_t srcHeight) noexcept {
    return BloomPushConstantBlock{
        .srcTexelSize  = computeSafeBloomTexelSize(srcWidth, srcHeight),
        .thresholdKnee = 0.0f,
        .intensity     = 1.0f,
        .passId        = kBloomPassDownsample,
        ._pad0         = 0,
        ._pad1         = 0,
        ._pad2         = 0,
    };
}

[[nodiscard]] inline BloomPushConstantBlock packBloomUpsamplePushConstants(
    std::uint32_t srcWidth,
    std::uint32_t srcHeight,
    float intensity) noexcept {
    const float safeIntensity =
        (std::isfinite(intensity) && intensity >= 0.0f)
            ? std::min(intensity, 16.0f)
            : 0.85f;
    return BloomPushConstantBlock{
        .srcTexelSize  = computeSafeBloomTexelSize(srcWidth, srcHeight),
        .thresholdKnee = 0.0f,
        .intensity     = safeIntensity,
        .passId        = kBloomPassUpsample,
        ._pad0         = 0,
        ._pad1         = 0,
        ._pad2         = 0,
    };
}

}  // namespace mgfx::pbr
