#pragma once

// Room03xSelection — Quiet Eclipse Sanctuary (`Room03x`).
// Uses the shared Procedural 2A fixed Mobile High / Direct4 / Quest3Panel policy
// (`Proc2AFixedRoomPolicy.h`), explicitly disambiguated from `Room03x2`.

#include <string>
#include <string_view>

#include "app/Proc2AFixedRoomPolicy.h"
#include "app/Room03x2Selection.h"

namespace mdojo {

inline constexpr std::string_view kRoom03xUri = "procedural2a://room03x/quiet-eclipse-v1";

inline constexpr Proc2AFixedRoomDescriptor kRoom03xPolicyDescriptor{
    .roomToken = "room03x",
    .uriPrefix = "procedural2a://room03x",
    .canonicalUri = kRoom03xUri,
    .unknownRecipeError = "unknown fixed Room03x recipe",
    .policyError = "Room03x requires its fixed Mobile High/Direct4/native-panel policy",
    .animatedDojo = false,
    .visualStars = false,
    .pinStarAndNebulaCounts = false,
    .pinnedStarCount = 0,
};

// Recognize the whole family so unsupported variants cannot fall through to GLB loading.
inline bool isRoom03x(std::string_view s) noexcept {
    return !isRoom03x2(s) && matchesProc2AFixedRoomPrefix(s, kRoom03xPolicyDescriptor);
}
inline std::string resolveRoom03x(std::string_view s) {
    return resolveProc2AFixedRoomUri(s, kRoom03xPolicyDescriptor);
}
inline void applyRoom03xSelection(AppOptions& o, std::string_view uri) {
    applyProc2AFixedRoomSelection(o, uri, kRoom03xPolicyDescriptor);
}
inline void validateRoom03xSelection(const AppOptions& o) {
    validateProc2AFixedRoomSelection(o, isRoom03x(o.roomAsset), kRoom03xPolicyDescriptor);
}

}  // namespace mdojo
