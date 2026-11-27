#pragma once

#include <stdexcept>
#include <string>
#include <string_view>

#include "app/AppOptions.h"
#include "app/Proc2BRoomPolicy.h"
#include "app/Room04b1RecipeGrammar.h"

namespace mdojo {
inline constexpr std::string_view kRoom04B1CanonicalUri = room04b1::kCanonicalUri;

[[nodiscard]] inline bool isProcedural2B4RoomUri(std::string_view path) noexcept {
    return room04b1::isRoomToken(path);
}
[[nodiscard]] inline std::string resolveRoom04B1Uri(std::string_view raw) {
    return resolveProc2BRecipeUri<room04b1::parse, room04b1::canonicalUri>(raw);
}
inline void applyRoom04B1Selection(AppOptions& o, std::string_view uri) {
    applyProc2BRoomSelection<room04b1::parse, room04b1::canonicalUri>(o, uri);
}
} // namespace mdojo
