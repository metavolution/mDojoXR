#pragma once

#include <stdexcept>
#include <string>
#include <string_view>
#include "app/AppOptions.h"
#include "app/Proc2BRoomPolicy.h"
#include "app/Room04b3RecipeGrammar.h"

namespace mdojo {
inline constexpr std::string_view kRoom04B3CanonicalUri = room04b3::kCanonicalUri;
[[nodiscard]] inline bool isProcedural2B4B3RoomUri(std::string_view path) noexcept {
    return room04b3::isRoomToken(path);
}
[[nodiscard]] inline std::string resolveRoom04B3Uri(std::string_view raw) {
    return resolveProc2BRecipeUri<room04b3::parse, room04b3::canonicalUri>(raw);
}
inline void applyRoom04B3Selection(AppOptions& options, std::string_view uri) {
    applyProc2BRoomSelection<room04b3::parse, room04b3::canonicalUri>(options, uri);
}
} // namespace mdojo
