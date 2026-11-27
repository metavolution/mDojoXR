#pragma once

// Lightweight, zero-mGFX CLI/URI selection helpers for `Procedural 2B` (`Room03B`).
// Kept dependency-free so `AppOptions.cpp`, `SceneAssetSelection.h`, and `MGFX_ENABLE_PROC2B=OFF`
// builds compile cleanly without linking `mGFX::procedural2B`.

#include <stdexcept>
#include <string>
#include <string_view>

#include "app/AppOptions.h"
#include "app/Proc2BRoomPolicy.h"
#include "app/Room03bRecipeGrammar.h"

namespace mdojo {

inline constexpr std::string_view kRoom03BCanonicalUri = room03b::kCanonicalUri;
inline constexpr auto kRoom03bVariants = room03b::kVariants;

[[nodiscard]] inline bool isProcedural2BRoomUri(std::string_view path) noexcept {
    return room03b::isRoomToken(path);
}

[[nodiscard]] inline std::string resolveRoom03BUri(std::string_view raw) {
    return resolveProc2BRecipeUri<room03b::parse, room03b::canonicalUri>(raw);
}

inline void applyRoom03BSelection(AppOptions& o, std::string_view uri) {
    applyProc2BRoomSelection<room03b::parse, room03b::canonicalUri>(o, uri);
}

} // namespace mdojo
