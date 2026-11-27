#pragma once

// Shared scalar grammar for the two authored Flow rooms. Only syntax is shared;
// each room retains its own host, recipe identity, layout and producer revision.
#include <array>
#include <expected>
#include <optional>
#include <string>
#include <string_view>

#include "app/Room03b2RecipeGrammar.h"
#include "app/UriQueryView.h"

namespace mdojo::flow_room {
using Tier = room03b2::Tier;
using Error = room03b2::Error;

struct Recipe {
    std::uint64_t seed = 42;
    float featureDensity = 1.0f;
    std::optional<Tier> explicitTier{};
};

[[nodiscard]] inline std::expected<Recipe, Error> parse(std::string_view text, std::string_view host) {
    if (text.empty() || text.size() > room03b::kMaxRecipeLength)
        return std::unexpected(Error{"empty or oversized Flow room recipe"});
    const auto q = text.find('?');
    if (text.substr(0, q) != host)
        return std::unexpected(Error{"invalid Flow room host"});

    constexpr std::array<uri_query::QueryFieldDescriptor, 4> kFields{{
        {"version", {}},
        {"seed", {}},
        {"density", {}},
        {"tier", {}},
    }};
    std::array<std::optional<std::string_view>, kFields.size()> values{};
    if (q != std::string_view::npos) {
        auto parsedFields = uri_query::parseQueryFields(text.substr(q + 1), kFields);
        if (!parsedFields) {
            switch (parsedFields.error().kind) {
            case uri_query::QueryFailureKind::EmptyQuery:
                return std::unexpected(Error{"empty Flow room query"});
            case uri_query::QueryFailureKind::EmptyPair:
                return std::unexpected(Error{"empty Flow room query pair"});
            case uri_query::QueryFailureKind::MalformedPair:
                return std::unexpected(Error{"malformed Flow room query pair"});
            case uri_query::QueryFailureKind::UnknownKey:
            case uri_query::QueryFailureKind::DuplicateKey:
                return std::unexpected(Error{"unknown or duplicate Flow room key"});
            }
        }
        values = *parsedFields;
    }

    Recipe recipe{};
    if (values[0] && *values[0] != "1") return std::unexpected(Error{"unsupported Flow room version"});
    if (values[1] && !uri_query::parseInteger(*values[1], recipe.seed))
        return std::unexpected(Error{"invalid Flow room seed"});
    if (values[2] && !uri_query::parseFiniteFloat(*values[2], recipe.featureDensity, 0.0f, 2.0f))
        return std::unexpected(Error{"invalid Flow room density"});
    if (values[3]) {
        if (*values[3] == "low") recipe.explicitTier = Tier::Low;
        else if (*values[3] == "med") recipe.explicitTier = Tier::Med;
        else if (*values[3] == "high") recipe.explicitTier = Tier::High;
        else return std::unexpected(Error{"invalid Flow room tier"});
    }
    return recipe;
}

[[nodiscard]] inline std::string canonicalUri(const Recipe& r, std::string_view host) {
    std::string out = std::string(host) + "?version=1&seed=" + std::to_string(r.seed)
        + "&density=" + uri_query::formatCanonicalFloat(r.featureDensity);
    if (r.explicitTier) {
        out += "&tier=";
        switch (*r.explicitTier) {
        case Tier::Low: out += "low"; break;
        case Tier::Med: out += "med"; break;
        case Tier::High: out += "high"; break;
        }
    }
    return out;
}
} // namespace mdojo::flow_room
