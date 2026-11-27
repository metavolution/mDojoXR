#pragma once

#include <array>
#include <cmath>
#include <cstdint>

namespace mgfx::vk {

// The packed CPU values recorded for the one view selected for readback.
// This does not attest sampled pixels, complete shader state, or GPU readback
// of the uniforms. Unknown is represented solely by known=false.
struct CapturedViewInputs {
    bool known = false;
    std::uint32_t viewCount = 0;
    std::uint32_t resourceViewSlot = 0;
    std::uint32_t capturedEyeIndex = 0;
    float rendererSeconds = 0;
    std::array<float,16> packedViewProjection{};
    std::array<float,3> eyePosition{};
    std::array<float,3> keyDirection{};
    std::array<float,3> keyRadiance{};
    // Exact non-negative integer payloads from shadowAtlasParams.zw.
    std::array<float,2> packedFill{};
    std::array<float,16> backgroundAtmosphere{};
    std::array<float,16> meshAtmosphere{};

    bool operator==(const CapturedViewInputs&) const = default;

    [[nodiscard]] bool valid() const noexcept {
        if (!known || (viewCount != 1 && viewCount != 2) || resourceViewSlot >= 2 ||
            capturedEyeIndex != 0 || !std::isfinite(rendererSeconds) || rendererSeconds < 0)
            return false;
        const auto finite=[](const auto& values) noexcept {
            for (float value:values) if (!std::isfinite(value)) return false;
            return true;
        };
        if (!finite(packedViewProjection) || !finite(eyePosition) || !finite(keyDirection) ||
            !finite(keyRadiance) || !finite(backgroundAtmosphere) || !finite(meshAtmosphere))
            return false;
        for (float value:packedFill)
            if (!std::isfinite(value) || value < 0 || value > 16777216.f || std::floor(value) != value)
                return false;
        return true;
    }
};

} // namespace mgfx::vk
