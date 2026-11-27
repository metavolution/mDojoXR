#pragma once

#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>

namespace mgfx::pbr {

inline constexpr std::uint32_t kClusterDepthSlices = 24U;

struct ClusterDepthMapping {
    float scale;
    float bias;
};

// Slice coordinate = log2(positive view depth) * scale + bias. Calculate in
// double so even very wide finite float clip ranges cannot overflow the ratio.
// The published float coefficients are the shared producer/consumer contract.
[[nodiscard]] inline std::optional<ClusterDepthMapping> makeClusterDepthMapping(
        float nearPlane, float farPlane) noexcept {
    if (!std::isfinite(nearPlane) || !std::isfinite(farPlane) ||
        nearPlane <= 0.0f || farPlane <= nearPlane) return std::nullopt;
    const double nearValue = static_cast<double>(nearPlane);
    const double range = std::log2(static_cast<double>(farPlane) / nearValue);
    const double scale = static_cast<double>(kClusterDepthSlices) / range;
    const double bias = -std::log2(nearValue) * scale;
    const double maxFloat = static_cast<double>(std::numeric_limits<float>::max());
    if (!std::isfinite(scale) || !std::isfinite(bias) || scale <= 0.0 ||
        scale > maxFloat || std::abs(bias) > maxFloat) return std::nullopt;
    const float packedScale = static_cast<float>(scale);
    const float packedBias = static_cast<float>(bias);
    if (!std::isfinite(packedScale) || !std::isfinite(packedBias) || packedScale <= 0.0f)
        return std::nullopt;
    return ClusterDepthMapping{packedScale, packedBias};
}

} // namespace mgfx::pbr
