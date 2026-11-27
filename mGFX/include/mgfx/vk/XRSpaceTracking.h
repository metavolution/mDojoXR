#pragma once

#include <openxr/openxr.h>

namespace mgfx::vk {

// A valid pose can be inferred or last-known. Canonical gameplay tracking
// requires both pose components to be valid and actively tracked.
[[nodiscard]] constexpr bool isFullyTrackedSpacePose(XrSpaceLocationFlags flags) noexcept {
    constexpr XrSpaceLocationFlags required =
        XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT |
        XR_SPACE_LOCATION_POSITION_TRACKED_BIT | XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT;
    return (flags & required) == required;
}

} // namespace mgfx::vk
