#pragma once

#include <stdexcept>

#include "render/Room01sContent.h"
#include "render/Room01sGlowShape.h"

namespace mdojo {

// Cold product art/admission facts. Renderer bloom remains a separate native
// feature: fixed local art may use the low-emission palette even when it is on.
struct DojoGameplayGlowPolicy {
    bool localGlow = false;
    bool meleePaletteBloom = false;
    Room01sGlowShape shape = Room01sGlowShape::Reference;
};

[[nodiscard]] inline DojoGameplayGlowPolicy resolveDojoGameplayGlowPolicy(
    bool localGlowRequired, bool recipeRequestsLocalGlow,
    bool translucencyAvailable, bool rendererMeleePaletteBloom,
    Room01sContent content = Room01sContent::Reference) {
    if (localGlowRequired && !translucencyAvailable) {
        throw std::invalid_argument("required local gameplay glow needs an admitted translucency path");
    }
    return {
        .localGlow = translucencyAvailable && (localGlowRequired || recipeRequestsLocalGlow),
        // Lean's readable state palette does not change with backend/fallback.
        .meleePaletteBloom = !localGlowRequired && rendererMeleePaletteBloom,
        .shape = isRoom01sLean(content)
            ? Room01sGlowShape::Compact : Room01sGlowShape::Reference,
    };
}

} // namespace mdojo
