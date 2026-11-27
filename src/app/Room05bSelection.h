#pragma once
#include "app/Proc2BRoomPolicy.h"
#include "app/Room05bRecipeGrammar.h"
namespace mdojo {
inline constexpr std::string_view kRoom05bCanonicalUri = room05b::kCanonicalUri;
[[nodiscard]] inline bool isRoom05bUri(std::string_view path) noexcept { return room05b::isRoomToken(path); }
[[nodiscard]] inline std::string resolveRoom05bUri(std::string_view raw) {
    return resolveProc2BRecipeUri<room05b::parse, room05b::canonicalUri>(raw);
}
inline void applyRoom05bSelection(AppOptions& o, std::string_view uri) {
    applyProc2BRoomSelection<room05b::parse, room05b::canonicalUri>(o, uri);
}
} // namespace mdojo
