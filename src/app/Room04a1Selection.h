#pragma once

// Room04a1Selection — Contemplative Pattern Sanctuary (`Room04a1`).
// Uses the shared Procedural 2A fixed Mobile High / Direct4 / Quest3Panel policy
// (`Proc2AFixedRoomPolicy.h`).

#include <string>
#include <string_view>

#include "app/Proc2AFixedRoomPolicy.h"

namespace mdojo {

inline constexpr std::string_view kRoom04a1Uri = "procedural2a://room04a1/contemplative-v1";

inline constexpr Proc2AFixedRoomDescriptor kRoom04a1PolicyDescriptor{
    .roomToken = "room04a1",
    .uriPrefix = "procedural2a://room04a1",
    .canonicalUri = kRoom04a1Uri,
    .unknownRecipeError = "unknown fixed Room04a1 recipe",
    .policyError = "Room04a1 requires its fixed Mobile High/Direct4/native-panel policy",
    .animatedDojo = false,
    .visualStars = false,
    .pinStarAndNebulaCounts = true,
    .pinnedStarCount = 0,
};

// Recognize unsupported family members so they cannot fall through to asset loading.
inline bool isRoom04a1(std::string_view s) noexcept {
    return matchesProc2AFixedRoomPrefix(s, kRoom04a1PolicyDescriptor);
}
inline std::string resolveRoom04a1(std::string_view s) {
    return resolveProc2AFixedRoomUri(s, kRoom04a1PolicyDescriptor);
}
inline void applyRoom04a1Selection(AppOptions& o, std::string_view uri) {
    applyProc2AFixedRoomSelection(o, uri, kRoom04a1PolicyDescriptor);
}
inline void validateRoom04a1Selection(const AppOptions& o) {
    validateProc2AFixedRoomSelection(o, isRoom04a1(o.roomAsset), kRoom04a1PolicyDescriptor);
}

}  // namespace mdojo
