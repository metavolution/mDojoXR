#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>

namespace mgfx {

// Per-frame renderer values only. The compute shader mirrors this 32-byte
// push block; no native resource, domain clock or acceptance authority lives here.
struct alignas(16) ReflectionTraceSettings {
    float strength = 0.0f;
    float maxRoughness = 0.6f;
    float thickness = 0.002f;
    float maxSteps = 32.0f;
    float stepSize = 0.25f;
    float fadeEdge = 0.1f;
    float roughBlur = 0.0f;
    float reserved = 0.0f;

    [[nodiscard]] bool valid() const noexcept {
        return std::isfinite(strength) && strength >= 0.0f &&
               std::isfinite(maxRoughness) && maxRoughness >= 0.0f && maxRoughness <= 1.0f &&
               std::isfinite(thickness) && thickness > 0.0f &&
               std::isfinite(maxSteps) && maxSteps >= 1.0f && maxSteps <= 128.0f &&
               std::isfinite(stepSize) && stepSize > 0.0f &&
               std::isfinite(fadeEdge) && fadeEdge >= 0.0f &&
               std::isfinite(roughBlur) && roughBlur >= 0.0f;
    }
};
static_assert(sizeof(ReflectionTraceSettings) == 32);
static_assert(offsetof(ReflectionTraceSettings, stepSize) == 16);
static_assert(offsetof(ReflectionTraceSettings, roughBlur) == 24);

enum class ReflectionRoute : std::uint8_t {
    Disabled,
    InlinePost,
    ComputeHdr,
};

// Construction owns capacity; this decision owns only the current contribution.
// A missing complete compute owner retains the existing inline implementation.
[[nodiscard]] inline ReflectionRoute resolveReflectionRoute(
    const ReflectionTraceSettings& settings,
    bool normalAvailable,
    bool computeAvailable) noexcept {
    if (!normalAvailable || !settings.valid() || settings.strength <= 0.0f ||
        settings.maxRoughness <= 0.0f) {
        return ReflectionRoute::Disabled;
    }
    return computeAvailable ? ReflectionRoute::ComputeHdr : ReflectionRoute::InlinePost;
}

} // namespace mgfx
