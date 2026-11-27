#pragma once

// Compatibility shim for older callers. Visual calibration is not desktop
// ownership; Quest and desktop intentionally share the same authored room
// composition while renderer quality policy chooses different feature budgets.

#include "render/DojoVisualProfile.h"

namespace mdojo {

using DojoDesktopVisualProfile = DojoVisualProfile;

[[nodiscard]] inline DojoDesktopVisualProfile dojoDesktopVisualProfile() {
    return dojoVisualProfile();
}

} // namespace mdojo
