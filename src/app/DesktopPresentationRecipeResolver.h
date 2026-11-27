#pragma once

// Composition-edge resolver for the durable desktop presentation recipe.
// DesktopPresentationRuntime owns resources and lifecycle only; it must not
// inspect raw process options. Keeping this resolver separate makes that
// dependency direction visible in the include graph.

#include "app/AmbientProbe.h"
#include "app/AppOptions.h"
#include "app/DesktopPresentationRuntime.h"
#include "app/DesktopQualityPolicy.h"

namespace mdojo {

[[nodiscard]] DesktopPresentationRecipe resolveDesktopPresentationRecipe(
    const AppOptions& options,
    const DesktopQualityResolution& quality,
    AmbientProbe activeAmbientProbe,
    const char* hudFont,
    bool hudEnabled);

}  // namespace mdojo
