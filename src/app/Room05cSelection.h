#pragma once
#include "app/Proc2BRoomPolicy.h"
#include "app/Room05cRecipeGrammar.h"
namespace mdojo {
inline constexpr std::string_view kRoom05cCanonicalUri = room05c::kCanonicalUri;
[[nodiscard]] inline bool isRoom05cUri(std::string_view path) noexcept { return room05c::isRoomToken(path); }
[[nodiscard]] inline std::string resolveRoom05cUri(std::string_view raw) {
    return resolveProc2BRecipeUri<room05c::parse, room05c::canonicalUri>(raw);
}
inline void applyRoom05cSelection(AppOptions& o, std::string_view uri) {
    applyProc2BRoomSelection<room05c::parse, room05c::canonicalUri>(o, uri);
}
} // namespace mdojo
