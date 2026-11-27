#pragma once

#include <cmath>
#include <cstdint>
#include <optional>
#include <span>

namespace mgfx::vk {

// Supported explicit display-refresh targets; zero preserves the runtime default.
[[nodiscard]] inline bool validXRDisplayRefreshRequest(float hz) noexcept {
    return std::isfinite(hz) &&
           (hz == 0.0f || hz == 72.0f || hz == 80.0f || hz == 90.0f || hz == 120.0f);
}
[[nodiscard]] inline bool validXRObservedRefreshRate(float hz) noexcept {
    return std::isfinite(hz) && hz > 0.0f && hz <= 1000.0f;
}
inline constexpr std::uint32_t kMaxXRDisplayRefreshRates = 64;
[[nodiscard]] inline bool containsXRDisplayRefreshRate(std::span<const float> rates, float request) noexcept {
    if (!validXRDisplayRefreshRequest(request) || request == 0.0f ||
        rates.empty() || rates.size() > kMaxXRDisplayRefreshRates) return false;
    bool found = false;
    for (const float rate : rates) {
        if (!validXRObservedRefreshRate(rate)) return false;
        found |= rate == request;
    }
    return found;
}

enum class XRDisplayRefreshRequestStatus : std::uint8_t {
    Disabled, Pending, Unsupported, EnumerationFailed, RequestFailed, Accepted
};
struct XRDisplayRefreshFacts {
    float requestedHz = 0.0f;
    std::optional<float> effectiveHz;
    bool extensionEnabled = false;
    bool requestAccepted = false; // Acknowledged request is not an observed rate.
    XRDisplayRefreshRequestStatus requestStatus = XRDisplayRefreshRequestStatus::Disabled;
    std::optional<std::int32_t> nativeResult;
    std::optional<std::int32_t> observationResult;
};
} // namespace mgfx::vk
