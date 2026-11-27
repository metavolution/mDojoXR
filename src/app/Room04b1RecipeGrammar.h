#pragma once

// Room04b1RecipeGrammar — Contemplative Sanctuary Successor (`Room04b1`) recipe contract.
//
// Provides a clean, isolated URI and recipe grammar (`procedural2B://room04b1`)
// for the `WorldPreset::ContemplativeSanctuary` world preset that composes L0
// `PatternSurfaceAdapter` bakes (`EnsoStroke`, `PolarRosette`, `WaveInterference`,
// `FlowLines`) and L1 `PathGraphBridge` -> `extrudePatternGraphRelief` 2.5D reliefs
// without altering frozen `Room03B` or `Room03B2` grammars or defaults.

#include <cstddef>
#include <cstdint>
#include <expected>
#include <string>
#include <string_view>

#include "app/SanctuaryRoomRecipeGrammar.h"

namespace mdojo::room04b1 {

inline constexpr std::string_view kCanonicalUri = "procedural2B://room04b1";
inline constexpr std::string_view kRecipeVersion = "mdojoxr.room04b1.recipe.v1";
inline constexpr std::size_t kMaxRecipeLength = room03b::kMaxRecipeLength;
inline constexpr std::uint64_t kDefaultSeed = 0x2B04D0102026ull;

inline constexpr sanctuary_room::RoomSpec kRoomSpec{
    .canonicalUri = kCanonicalUri,
    .lowerHost = "room04b1",
    .upperHost = "room04B1",
    .diagnosticLabel = "Room04B1",
};

using Tier = sanctuary_room::Tier;
using PulsePath = sanctuary_room::PulsePath;
using Error = sanctuary_room::Error;
using Recipe = sanctuary_room::RecipeTemplate<kDefaultSeed>;

[[nodiscard]] inline bool isRoomToken(std::string_view text) noexcept {
    return sanctuary_room::isRoomToken(text, kRoomSpec);
}

[[nodiscard]] inline std::expected<Recipe, Error> parse(std::string_view text) {
    return sanctuary_room::parse<kDefaultSeed>(text, kRoomSpec);
}

[[nodiscard]] inline std::string canonicalUri(const Recipe& r) {
    return sanctuary_room::canonicalUri(r, kRoomSpec);
}

}  // namespace mdojo::room04b1
