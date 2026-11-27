// Independent L01 room: rooml0202. Original room: room03s2.
#pragma once

// RoomL0202Selection — Enclosed Zen Botanical Courtyard (`RoomL0202`).
// Uses the shared Procedural 2A fixed Mobile High / Direct4 / Quest3Panel policy
// (`Proc2AFixedRoomPolicy.h`) with static enclosed lighting (`starCount = 0`).

#include <string>
#include <string_view>

#include "app/Proc2AFixedRoomPolicy.h"

namespace mdojo {

inline constexpr std::string_view kRoomL0202Uri = "procedural2a://rooml0202/zen-enclosed-v1";

inline constexpr Proc2AFixedRoomDescriptor kRoomL0202PolicyDescriptor{
    .roomToken = "rooml0202",
    .uriPrefix = "procedural2a://rooml0202",
    .canonicalUri = kRoomL0202Uri,
    .unknownRecipeError = "unknown fixed RoomL0202 recipe",
    .policyError = "RoomL0202 requires its fixed Mobile High/Direct4/native-panel policy",
    .animatedDojo = false,
    .visualStars = false,
    .pinStarAndNebulaCounts = true,
    .pinnedStarCount = 0,
};

// Recognize unsupported family members so they cannot fall through to asset loading.
inline bool isRoomL0202(std::string_view s) noexcept {
    return matchesProc2AFixedRoomPrefix(s, kRoomL0202PolicyDescriptor);
}
inline std::string resolveRoomL0202(std::string_view s) {
    return resolveProc2AFixedRoomUri(s, kRoomL0202PolicyDescriptor);
}
inline void applyRoomL0202Selection(AppOptions& o, std::string_view uri) {
    applyProc2AFixedRoomSelection(o, uri, kRoomL0202PolicyDescriptor);
}
inline void validateRoomL0202Selection(const AppOptions& o) {
    validateProc2AFixedRoomSelection(o, isRoomL0202(o.roomAsset), kRoomL0202PolicyDescriptor);
}


// Root product compatibility aliases for shared-host overlay compilation (Option D1).
inline constexpr std::string_view kRoom03s2Uri = kRoomL0202Uri;
inline bool isRoom03s2(std::string_view s) noexcept { return isRoomL0202(s); }
inline std::string resolveRoom03s2(std::string_view s) { return resolveRoomL0202(s); }
inline void applyRoom03s2Selection(AppOptions& o, std::string_view uri) { applyRoomL0202Selection(o, uri); }
inline void validateRoom03s2Selection(const AppOptions& o) { validateRoomL0202Selection(o); }
}  // namespace mdojo
