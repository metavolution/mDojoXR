#pragma once

#include <cstdint>

namespace mgfx {

// Visibility is object intent, independent of material, room and quality tier.
// AlwaysRender bypasses optional renderer visibility rejection and far clipping
// for submitted geometry. Near/side clipping, view masks and foreground depth
// occlusion still apply. Beyond-far surfaces share the furthest usable depth;
// this policy does not provide resolved depth ordering at arbitrary distances.
enum class VisibilityPolicy : std::uint8_t {
    Normal,
    AlwaysRender,
};

[[nodiscard]] constexpr bool isValidVisibilityPolicy(VisibilityPolicy policy) noexcept {
    return policy == VisibilityPolicy::Normal || policy == VisibilityPolicy::AlwaysRender;
}

} // namespace mgfx
