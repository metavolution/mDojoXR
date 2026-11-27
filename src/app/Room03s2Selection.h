#pragma once

// Room03s2Selection — Enclosed Zen Botanical Courtyard (`Room03s2`).
// Uses the shared Procedural 2A fixed Mobile High / Direct4 / Quest3Panel policy
// (`Proc2AFixedRoomPolicy.h`) with static enclosed lighting (`starCount = 0`).

#include <string>
#include <string_view>

#include "app/Proc2AFixedRoomPolicy.h"

namespace mdojo {

inline constexpr std::string_view kRoom03s2Uri = "procedural2a://room03s2/zen-enclosed-v1";

inline constexpr Proc2AFixedRoomDescriptor kRoom03s2PolicyDescriptor{
    .roomToken = "room03s2",
    .uriPrefix = "procedural2a://room03s2",
    .canonicalUri = kRoom03s2Uri,
    .unknownRecipeError = "unknown fixed Room03s2 recipe",
    .policyError = "Room03s2 requires its fixed Mobile High/Direct4/native-panel policy",
    .animatedDojo = false,
    .visualStars = false,
    .pinStarAndNebulaCounts = true,
    .pinnedStarCount = 0,
};

// Recognize unsupported family members so they cannot fall through to asset loading.
inline bool isRoom03s2(std::string_view s) noexcept {
    return matchesProc2AFixedRoomPrefix(s, kRoom03s2PolicyDescriptor);
}
inline std::string resolveRoom03s2(std::string_view s) {
    return resolveProc2AFixedRoomUri(s, kRoom03s2PolicyDescriptor);
}
inline void applyRoom03s2Selection(AppOptions& o, std::string_view uri) {
    applyProc2AFixedRoomSelection(o, uri, kRoom03s2PolicyDescriptor);
}
inline void validateRoom03s2Selection(const AppOptions& o) {
    validateProc2AFixedRoomSelection(o, isRoom03s2(o.roomAsset), kRoom03s2PolicyDescriptor);
}

}  // namespace mdojo
