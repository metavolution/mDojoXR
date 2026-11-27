#pragma once

// App-owned admission policy for the quarantined mesh-ambient diagnostic.
// The probe value itself is lightweight (AmbientProbe.h); only this resolver
// depends on graphics-quality policy. This prevents CLI/runtime option data
// from importing renderer/content preparation dependencies transitively.

#include "app/AmbientProbe.h"
#include "app/GraphicsQualityPolicy.h"

namespace mdojo {

// Ambient diagnostics are product-level desktop experiments, not synonyms for
// an internal mGFX tier string. Admit them only through the same public
// Profile x Detail authority that selects scene budgets and renderer ownership.
[[nodiscard]] constexpr AmbientProbe resolveAmbientProbe(
    AmbientProbe requested, const ResolvedGraphicsQuality& quality) noexcept {
    return quality.profile == GraphicsProfile::Desktop &&
                   quality.detail == GraphicsDetail::High
        ? requested
        : AmbientProbe::Stable;
}

}  // namespace mdojo
