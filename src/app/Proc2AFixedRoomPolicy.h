#pragma once

// Proc2AFixedRoomPolicy — Unified, table-driven policy descriptor for Procedural 2A
// Quest 3 benchmark & creative rooms (`Room03s2`, `Room04x1`, `Room03m`, `Room03x`, `Room03x2`).
//
// ─── ARCHITECTURAL & EDUCATIONAL OVERVIEW ──────────────────────────────────
// Why do Procedural 2A rooms pin a fixed rendering envelope?
//   1. Tile-Local 4x MSAA Direct-Forward (`Room01sRenderRecipe::Direct4`):
//      On mobile tiled GPUs (Adreno 740 on Quest 3), 4x MSAA resolved inside on-chip
//      GMEM/tile memory avoids full-frame offscreen color/bloom/resolve passes while
//      delivering clean sub-pixel anti-aliasing on botanical stems, katana blades,
//      and procedural neon/star streaks at 72/90 Hz.
//   2. Native Panel Resolution (`QuestEyeResolution::Quest3Panel`, 1.0x scales, Foveation Off):
//      Comparable frame-time telemetry requires every room to render the exact same
//      2064x2208 per-eye pixel grid without variable resolution or FFR confounding.
//   3. Direct-Output Dithering (`directDitherEnabled = true`):
//      Because Direct4 writes straight into the 8-bit sRGB swapchain without a
//      post-process tonemap pass, blue-noise/IGN dithering in the fragment shader
//      prevents Mach banding across dark twilight/space gradients.
//
// By centralizing this shared invariant in `Proc2AFixedRoomDescriptor`, each room
// header (`Room03s2Selection.h`, `Room04x1Selection.h`, etc.) declares only its
// unique identity and visual toggles (`animatedDojo`, `visualStars`, `pinnedStarCount`),
// eliminating 5x duplicated policy-pinning and validation blocks.
// ───────────────────────────────────────────────────────────────────────────

#include <stdexcept>
#include <string>
#include <string_view>

#include "app/AppOptions.h"

namespace mdojo {

struct Proc2AFixedRoomDescriptor {
    std::string_view roomToken;
    std::string_view uriPrefix;
    std::string_view canonicalUri;
    const char* unknownRecipeError;
    const char* policyError;
    bool animatedDojo = false;
    bool visualStars = false;
    bool pinStarAndNebulaCounts = false;
    int pinnedStarCount = 0;
};

[[nodiscard]] inline constexpr bool matchesProc2AFixedRoomPrefix(
    std::string_view s,
    const Proc2AFixedRoomDescriptor& d) noexcept {
    return s.starts_with(d.roomToken) || s.starts_with(d.uriPrefix);
}

[[nodiscard]] inline std::string resolveProc2AFixedRoomUri(
    std::string_view s,
    const Proc2AFixedRoomDescriptor& d) {
    if (s == d.roomToken || s == d.canonicalUri) {
        return std::string(d.canonicalUri);
    }
    throw std::invalid_argument(d.unknownRecipeError);
}

inline void applyProc2AFixedRoomSelection(
    AppOptions& o,
    std::string_view uri,
    const Proc2AFixedRoomDescriptor& d) {
    o.roomAsset = resolveProc2AFixedRoomUri(uri, d);
    o.proceduralRoom = o.forestRoom = o.forestAstraRoom = false;
    o.room01sContent = Room01sContent::Reference;
    o.room01sGeometry = Room01sGeometry::Imported;
    o.room01sPrototype3 = false;
    o.room01sRenderRecipe = Room01sRenderRecipe::Direct4;
    o.graphicsProfile = "mobile";
    o.graphicsDetail = "high";
    o.sceneTheme = SceneTheme::Off;
    o.questEyeResolution = QuestEyeResolution::Quest3Panel;
    o.questEyeRenderScale = o.sceneRenderScale = 1.0f;
    o.questFoveation = QuestFoveationMode::Off;
    o.directDitherEnabled = true;
    o.visualGlow = true;
    o.visualLed = false;
    o.visualStars = d.visualStars;
    o.animatedDojo = d.animatedDojo;
    if (d.pinStarAndNebulaCounts) {
        o.visualNebula = false;
        o.starCount = d.pinnedStarCount;
        o.nebulaCount = 0;
    }
}

inline void validateProc2AFixedRoomSelection(
    const AppOptions& o,
    bool isThisRoom,
    const Proc2AFixedRoomDescriptor& d) {
    if (!isThisRoom) return;
    (void)resolveProc2AFixedRoomUri(o.roomAsset, d);
    const bool baseValid =
        o.graphicsProfile == "mobile" &&
        o.graphicsDetail == "high" &&
        o.room01sRenderRecipe == Room01sRenderRecipe::Direct4 &&
        o.sceneTheme == SceneTheme::Off &&
        o.sceneRenderScale == 1.0f &&
        o.questEyeRenderScale == 1.0f &&
        o.questEyeResolution == QuestEyeResolution::Quest3Panel &&
        o.questFoveation == QuestFoveationMode::Off &&
        o.room01sContent == Room01sContent::Reference &&
        o.room01sGeometry == Room01sGeometry::Imported &&
        !o.room01sPrototype3 &&
        o.animatedDojo == d.animatedDojo &&
        o.visualGlow &&
        o.visualStars == d.visualStars &&
        !o.visualLed &&
        !o.proceduralRoom &&
        !o.forestRoom &&
        !o.forestAstraRoom &&
        o.directDitherEnabled;
    const bool countsValid = !d.pinStarAndNebulaCounts ||
        (!o.visualNebula && o.starCount == d.pinnedStarCount && o.nebulaCount == 0);
    if (!baseValid || !countsValid) {
        throw std::invalid_argument(d.policyError);
    }
}

}  // namespace mdojo
