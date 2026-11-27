#pragma once
// Versioned Flow Sanctuary. The bare legacy room name keeps its original meaning.
#include "app/FlowRoomRecipeGrammar.h"
namespace mdojo::room05c {
inline constexpr std::string_view kCanonicalUri = "procedural2B://room05c";
inline constexpr std::string_view kRecipeVersion = "mdojoxr.room05c.recipe.v1";
using Tier = flow_room::Tier;
using Error = flow_room::Error;
using Recipe = flow_room::Recipe;
[[nodiscard]] inline bool isRoomToken(std::string_view text) noexcept {
    return text.starts_with(kCanonicalUri);
}
[[nodiscard]] inline std::expected<Recipe, Error> parse(std::string_view text) {
    return flow_room::parse(text, kCanonicalUri);
}
[[nodiscard]] inline std::string canonicalUri(const Recipe& recipe) {
    return flow_room::canonicalUri(recipe, kCanonicalUri);
}
} // namespace mdojo::room05c
