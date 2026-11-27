#pragma once

// Room03x2Selection — Tidal Archive Sanctuary (`Room03x2`).
// Uses the shared Procedural 2A fixed Mobile High / Direct4 / Quest3Panel policy
// (`Proc2AFixedRoomPolicy.h`).

#include <string>
#include <string_view>

#include "app/Proc2AFixedRoomPolicy.h"

namespace mdojo {

inline constexpr std::string_view kRoom03x2Uri = "procedural2a://room03x2/tidal-archive-v1";

inline constexpr Proc2AFixedRoomDescriptor kRoom03x2PolicyDescriptor{
    .roomToken = "room03x2",
    .uriPrefix = "procedural2a://room03x2",
    .canonicalUri = kRoom03x2Uri,
    .unknownRecipeError = "unknown fixed Room03x2 recipe",
    .policyError = "Room03x2 requires its fixed Mobile High/Direct4/native-panel policy",
    .animatedDojo = false,
    .visualStars = false,
    .pinStarAndNebulaCounts = false,
    .pinnedStarCount = 0,
};

// Recognize unsupported family members so they cannot fall through to asset loading.
inline bool isRoom03x2(std::string_view s) noexcept {
    return matchesProc2AFixedRoomPrefix(s, kRoom03x2PolicyDescriptor);
}
inline std::string resolveRoom03x2(std::string_view s) {
    return resolveProc2AFixedRoomUri(s, kRoom03x2PolicyDescriptor);
}
inline void applyRoom03x2Selection(AppOptions& o, std::string_view uri) {
    applyProc2AFixedRoomSelection(o, uri, kRoom03x2PolicyDescriptor);
}
inline void validateRoom03x2Selection(const AppOptions& o) {
    validateProc2AFixedRoomSelection(o, isRoom03x2(o.roomAsset), kRoom03x2PolicyDescriptor);
}

}  // namespace mdojo
