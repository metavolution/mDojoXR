#pragma once

// Independent archive-style room recipe. The selected preset is part of both
// the requested and effective identity; host tier resolution never changes it.
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>

#include "app/SanctuaryRoomRecipeGrammar.h"
#include "app/UriQueryView.h"

namespace mdojo::room04b3 {

inline constexpr std::string_view kCanonicalUri = "procedural2B://room04b3";
inline constexpr std::string_view kRecipeVersion = "mdojoxr.room04b3.recipe.v1";
inline constexpr std::size_t kMaxRecipeLength = room03b::kMaxRecipeLength;
using Tier = room03b2::Tier;
using Error = room03b2::Error;

enum class Preset { OrbitalNight, CyanGrid, AmberCircuit, MistGrove, DeepGrove, LeafGrove };
inline constexpr std::array<std::string_view, 6> kPresetNames{{
    "orbital-night", "cyan-grid", "amber-circuit", "mist-grove", "deep-grove", "leaf-grove"
}};

struct Recipe {
    Preset preset = Preset::OrbitalNight;
    std::uint64_t seed = 42;
    float featureDensity = 1.0f;
    std::optional<Tier> explicitTier{};
};

inline constexpr sanctuary_room::RoomSpec kRoomSpec{
    .canonicalUri = kCanonicalUri,
    .lowerHost = "room04b3",
    .upperHost = "room04B3",
    .diagnosticLabel = "Room04B3",
};

[[nodiscard]] inline bool isRoomToken(std::string_view text) noexcept {
    return sanctuary_room::isRoomToken(text, kRoomSpec);
}

[[nodiscard]] inline std::expected<Recipe, Error> parse(std::string_view text) {
    if (text.empty() || text.size() > kMaxRecipeLength)
        return std::unexpected(Error{"empty or oversized Room04B3 recipe"});
    const auto q = text.find('?');
    const auto path = room03b::detail::stripScheme(text.substr(0, q));
    if (path != "room04b3" && path != "room04B3")
        return std::unexpected(Error{"invalid Room04B3 host"});

    Recipe recipe{};
    if (q == std::string_view::npos) return recipe;

    constexpr std::array<uri_query::QueryFieldDescriptor, 4> kFields{{
        {"preset", {}},
        {"seed", {}},
        {"density", {}},
        {"tier", {}},
    }};
    const auto parsedFields = uri_query::parseQueryFields(text.substr(q + 1), kFields);
    if (!parsedFields) {
        const auto& err = parsedFields.error();
        switch (err.kind) {
        case uri_query::QueryFailureKind::EmptyQuery:
            return std::unexpected(Error{"empty Room04B3 query"});
        case uri_query::QueryFailureKind::EmptyPair:
            return std::unexpected(Error{"empty Room04B3 query pair"});
        case uri_query::QueryFailureKind::MalformedPair:
            return std::unexpected(Error{"malformed Room04B3 query pair"});
        case uri_query::QueryFailureKind::UnknownKey:
            return std::unexpected(Error{"unknown Room04B3 key: " + std::string(err.token)});
        case uri_query::QueryFailureKind::DuplicateKey:
            return std::unexpected(Error{"duplicate Room04B3 " + std::string(err.token)});
        }
    }

    const auto& values = *parsedFields;
    if (values[0]) {
        std::size_t index = 0;
        for (; index < kPresetNames.size() && kPresetNames[index] != *values[0]; ++index) {}
        if (index == kPresetNames.size()) return std::unexpected(Error{"invalid Room04B3 preset"});
        recipe.preset = static_cast<Preset>(index);
    }
    if (values[1] && !uri_query::parseInteger(*values[1], recipe.seed))
        return std::unexpected(Error{"invalid or duplicate Room04B3 seed"});
    if (values[2] && !uri_query::parseFiniteFloat(*values[2], recipe.featureDensity, 0.0f, 2.0f))
        return std::unexpected(Error{"invalid or duplicate Room04B3 density"});
    if (values[3]) {
        Tier tier{};
        if (!sanctuary_room::parseTierWithHostAliases(*values[3], tier))
            return std::unexpected(Error{"invalid Room04B3 tier"});
        recipe.explicitTier = tier;
    }
    return recipe;
}

[[nodiscard]] inline std::string canonicalUri(const Recipe& recipe) {
    std::string out(kCanonicalUri);
    out += "?preset=";
    out += kPresetNames.at(static_cast<std::size_t>(recipe.preset));
    out += "&seed=" + std::to_string(recipe.seed);
    out += "&density=" + uri_query::formatCanonicalFloat(recipe.featureDensity);
    if (recipe.explicitTier) {
        out += "&tier=";
        out += sanctuary_room::canonicalTierName(*recipe.explicitTier);
    }
    return out;
}

}  // namespace mdojo::room04b3
