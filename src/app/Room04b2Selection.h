#pragma once

#include <stdexcept>
#include <string>
#include <string_view>

#include "app/AppOptions.h"
#include "app/Proc2BRoomPolicy.h"
#include "app/Room04b2RecipeGrammar.h"

namespace mdojo {
inline constexpr std::string_view kRoom04B2CanonicalUri = room04b2::kCanonicalUri;

[[nodiscard]] inline bool isProcedural2B4B2RoomUri(std::string_view path) noexcept {
    return room04b2::isRoomToken(path);
}
[[nodiscard]] inline std::string resolveRoom04B2Uri(std::string_view raw) {
    return resolveProc2BRecipeUri<room04b2::parse, room04b2::canonicalUri>(raw);
}
inline void applyRoom04B2Selection(AppOptions& o, std::string_view uri) {
    applyProc2BRoomSelection<room04b2::parse, room04b2::canonicalUri>(o, uri);
}
} // namespace mdojo
