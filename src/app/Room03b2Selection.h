#pragma once

#include <stdexcept>
#include <string>
#include <string_view>

#include "app/AppOptions.h"
#include "app/Proc2BRoomPolicy.h"
#include "app/Room03b2RecipeGrammar.h"

namespace mdojo {
inline constexpr std::string_view kRoom03B2CanonicalUri = room03b2::kCanonicalUri;
inline constexpr auto kRoom03b2Variants = room03b2::kVariants;

[[nodiscard]] inline bool isProcedural2B2RoomUri(std::string_view path) noexcept {
    return room03b2::isRoomToken(path);
}
[[nodiscard]] inline std::string resolveRoom03B2Uri(std::string_view raw) {
    return resolveProc2BRecipeUri<room03b2::parse, room03b2::canonicalUri>(raw);
}
inline void applyRoom03B2Selection(AppOptions& o, std::string_view uri) {
    applyProc2BRoomSelection<room03b2::parse, room03b2::canonicalUri>(o, uri);
}
} // namespace mdojo
