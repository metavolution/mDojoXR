#pragma once

// Room04x1Selection — starfield-01 SpaceWalk (`Room04x1`).
// Uses the shared Procedural 2A fixed Mobile High / Direct4 / Quest3Panel policy
// (`Proc2AFixedRoomPolicy.h`) with axial star-stream motion (`kRoom04x1StarCount = 384`).

#include <string>
#include <string_view>

#include "app/Proc2AFixedRoomPolicy.h"
#include "../../mGFX/procedural2A/include/mgfx/procedural2A/StarStreamMotion.h"

namespace mdojo {

inline constexpr int kRoom04x1StarCount =
    static_cast<int>(mgfx::proc2a::starStreamLayerCount * mgfx::proc2a::starStreamStarsPerLayer);
inline constexpr std::string_view kRoom04x1Uri = "procedural2a://room04x1/starfield-01";

inline constexpr Proc2AFixedRoomDescriptor kRoom04x1PolicyDescriptor{
    .roomToken = "room04x1",
    .uriPrefix = "procedural2a://room04x1",
    .canonicalUri = kRoom04x1Uri,
    .unknownRecipeError = "unknown fixed Room04x1 recipe",
    .policyError = "Room04x1 requires its fixed Mobile High/Direct4/native-panel policy",
    .animatedDojo = true,
    .visualStars = true,
    .pinStarAndNebulaCounts = true,
    .pinnedStarCount = kRoom04x1StarCount,
};

// Recognize unsupported family members so they cannot fall through to asset loading.
inline bool isRoom04x1(std::string_view s) noexcept {
    return matchesProc2AFixedRoomPrefix(s, kRoom04x1PolicyDescriptor);
}
inline std::string resolveRoom04x1(std::string_view s) {
    return resolveProc2AFixedRoomUri(s, kRoom04x1PolicyDescriptor);
}
inline void applyRoom04x1Selection(AppOptions& o, std::string_view uri) {
    applyProc2AFixedRoomSelection(o, uri, kRoom04x1PolicyDescriptor);
}
inline void validateRoom04x1Selection(const AppOptions& o) {
    validateProc2AFixedRoomSelection(o, isRoom04x1(o.roomAsset), kRoom04x1PolicyDescriptor);
}

}  // namespace mdojo
