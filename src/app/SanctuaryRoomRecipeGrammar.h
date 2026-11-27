#pragma once

// SanctuaryRoomRecipeGrammar.h — Shared URI & Scalar Grammar for Sanctuary Study Worlds
//
// ─── ARCHITECTURAL & EDUCATIONAL OVERVIEW ──────────────────────────────────
// `Room04b1` (Contemplative Sanctuary) and `Room04b2` (Mineral River Sanctuary)
// expose an identical 21-field procedural study schema (`version`, `seed`,
// `density`, `tier`, `botany`, `circuit`, `warmth`, `curvature`, `symmetry`,
// `patina`, `emission`, `morphology`, `starfield`, `portal`, `animate`,
// `breathing`, `pulse`, `wind`, `intensity`, `speed`, `pulsepath`), while each
// room maintains its own host authority, recipe version string, and default
// deterministic seed.
//
// Paralleling `FlowRoomRecipeGrammar.h`, this header factors that shared syntax,
// validation, canonical serialization, and `room03b2::Recipe` projection onto
// `UriQueryView.h` so both rooms remain distinct types with zero duplicated
// parser or composition mapping code.
// ───────────────────────────────────────────────────────────────────────────

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>

#include "app/Room03b2RecipeGrammar.h"
#include "app/UriQueryView.h"

namespace mdojo::sanctuary_room {

using Tier = room03b2::Tier;
using PulsePath = room03b2::PulsePath;
using Error = room03b2::Error;

struct RoomSpec {
    std::string_view canonicalUri{};
    std::string_view lowerHost{};
    std::string_view upperHost{};
    std::string_view diagnosticLabel{};
};

template <std::uint64_t DefaultSeed>
struct RecipeTemplate {
    std::uint64_t seed = DefaultSeed;
    float featureDensity = 1.0f;
    std::optional<Tier> explicitTier{};
    std::optional<float> botanyOverride{};
    std::optional<float> circuitOverride{};
    float warmth = 0.58f;
    float organicCurvature = 0.55f;
    float symmetry = 0.50f;
    float patina = 0.62f;
    float emissiveActivity = 0.35f;
    std::uint32_t morphologyComplexity = 1u;
    bool starfield = true;
    bool openFrontPortal = false;
    bool animate = true;
    bool breathing = true;
    bool pulse = true;
    float wind = 0.18f;
    float intensity = 1.0f;
    float speed = 1.0f;
    PulsePath pulsePath = PulsePath::Loop;
};

inline constexpr std::array<uri_query::QueryFieldDescriptor, 21> kFields{{
    {"version", {}},
    {"seed", {}},
    {"density", {}},
    {"tier", {}},
    {"botany", {}},
    {"circuit", {}},
    {"warmth", {}},
    {"curvature", {}},
    {"symmetry", {}},
    {"patina", {}},
    {"emission", {}},
    {"morphology", {}},
    {"starfield", {}},
    {"portal", {}},
    {"animate", {}},
    {"breathing", {}},
    {"pulse", {}},
    {"wind", {}},
    {"intensity", {}},
    {"speed", {}},
    {"pulsepath", {}},
}};

[[nodiscard]] inline bool isRoomToken(std::string_view text, const RoomSpec& spec) noexcept {
    const auto path = room03b::detail::stripScheme(text.substr(0, text.find('?')));
    return path.starts_with(spec.lowerHost) || path.starts_with(spec.upperHost);
}

[[nodiscard]] inline bool parseTierWithHostAliases(std::string_view text, Tier& out) noexcept {
    if (text == "low") {
        out = Tier::Low;
        return true;
    }
    if (text == "med" || text == "mobile") {
        out = Tier::Med;
        return true;
    }
    if (text == "high" || text == "desktop") {
        out = Tier::High;
        return true;
    }
    return false;
}

[[nodiscard]] constexpr std::string_view canonicalTierName(Tier tier) noexcept {
    switch (tier) {
    case Tier::Low: return "low";
    case Tier::Med: return "med";
    case Tier::High: return "high";
    }
    return "med";
}

template <std::uint64_t DefaultSeed>
[[nodiscard]] inline std::expected<RecipeTemplate<DefaultSeed>, Error> parse(
    std::string_view text, const RoomSpec& spec) {
    const std::string label(spec.diagnosticLabel);
    if (text.empty() || text.size() > room03b::kMaxRecipeLength) {
        return std::unexpected(Error{"empty or oversized " + label + " recipe"});
    }
    const auto q = text.find('?');
    const auto path = room03b::detail::stripScheme(text.substr(0, q));
    if (path != spec.lowerHost && path != spec.upperHost) {
        return std::unexpected(Error{"invalid " + label + " host"});
    }

    std::array<std::optional<std::string_view>, kFields.size()> values{};
    if (q != std::string_view::npos) {
        const auto parsedFields = uri_query::parseQueryFields(text.substr(q + 1), kFields);
        if (!parsedFields) {
            const auto& err = parsedFields.error();
            switch (err.kind) {
            case uri_query::QueryFailureKind::EmptyQuery:
                return std::unexpected(Error{"empty " + label + " query"});
            case uri_query::QueryFailureKind::EmptyPair:
                return std::unexpected(Error{"empty " + label + " query pair"});
            case uri_query::QueryFailureKind::MalformedPair:
                return std::unexpected(Error{"malformed " + label + " query pair"});
            case uri_query::QueryFailureKind::UnknownKey:
                return std::unexpected(Error{"unknown " + label + " key: " + std::string(err.token)});
            case uri_query::QueryFailureKind::DuplicateKey:
                return std::unexpected(Error{"duplicate " + label + " key: " + std::string(err.token)});
            }
        }
        values = *parsedFields;
    }

    RecipeTemplate<DefaultSeed> recipe{};
    if (values[0] && *values[0] != "1") {
        return std::unexpected(Error{"unsupported " + label + " recipe version"});
    }
    if (values[1] && !uri_query::parseInteger(*values[1], recipe.seed)) {
        return std::unexpected(Error{"invalid " + label + " seed"});
    }
    if (values[2] && !uri_query::parseFiniteFloat(*values[2], recipe.featureDensity, 0.0f, 2.0f)) {
        return std::unexpected(Error{"invalid " + label + " density"});
    }
    if (values[3]) {
        Tier tier{};
        if (!parseTierWithHostAliases(*values[3], tier)) {
            return std::unexpected(Error{"invalid " + label + " tier"});
        }
        recipe.explicitTier = tier;
    }

    auto parseOptionalUnitFloat = [&](std::size_t index, std::optional<float>& target) noexcept {
        if (!values[index]) return true;
        float value = 0.0f;
        if (!uri_query::parseFiniteFloat(*values[index], value, 0.0f, 1.0f)) return false;
        target = value;
        return true;
    };
    if (!parseOptionalUnitFloat(4, recipe.botanyOverride) ||
        !parseOptionalUnitFloat(5, recipe.circuitOverride)) {
        return std::unexpected(Error{"invalid " + label + " botany or circuit override"});
    }
    if ((values[6] && !uri_query::parseFiniteFloat(*values[6], recipe.warmth, 0.0f, 1.0f)) ||
        (values[7] && !uri_query::parseFiniteFloat(*values[7], recipe.organicCurvature, 0.0f, 1.0f)) ||
        (values[8] && !uri_query::parseFiniteFloat(*values[8], recipe.symmetry, 0.0f, 1.0f)) ||
        (values[9] && !uri_query::parseFiniteFloat(*values[9], recipe.patina, 0.0f, 1.0f)) ||
        (values[10] && !uri_query::parseFiniteFloat(*values[10], recipe.emissiveActivity, 0.0f, 1.0f))) {
        return std::unexpected(Error{"invalid " + label + " appearance control"});
    }
    if (values[11] && !uri_query::parseBoundedInteger<std::uint32_t>(
                          *values[11], recipe.morphologyComplexity, 0u, 2u)) {
        return std::unexpected(Error{"invalid " + label + " morphology"});
    }
    if ((values[12] && !uri_query::parseBoolean(*values[12], recipe.starfield, uri_query::BooleanStyle::StrictOnOff)) ||
        (values[13] && !uri_query::parseBoolean(*values[13], recipe.openFrontPortal, uri_query::BooleanStyle::StrictOnOff)) ||
        (values[14] && !uri_query::parseBoolean(*values[14], recipe.animate, uri_query::BooleanStyle::StrictOnOff)) ||
        (values[15] && !uri_query::parseBoolean(*values[15], recipe.breathing, uri_query::BooleanStyle::StrictOnOff)) ||
        (values[16] && !uri_query::parseBoolean(*values[16], recipe.pulse, uri_query::BooleanStyle::StrictOnOff))) {
        return std::unexpected(Error{"invalid " + label + " boolean"});
    }
    if (values[17] && !uri_query::parseFiniteFloat(*values[17], recipe.wind, 0.0f, 1.0f)) {
        return std::unexpected(Error{"invalid " + label + " wind"});
    }
    if ((values[18] && !uri_query::parseFiniteFloat(*values[18], recipe.intensity, 0.0f, 2.0f)) ||
        (values[19] && !uri_query::parseFiniteFloat(*values[19], recipe.speed, 0.0f, 2.0f))) {
        return std::unexpected(Error{"invalid " + label + " intensity or speed"});
    }
    if (values[20]) {
        if (*values[20] == "loop") recipe.pulsePath = PulsePath::Loop;
        else if (*values[20] == "pingpong") recipe.pulsePath = PulsePath::PingPong;
        else return std::unexpected(Error{"invalid " + label + " pulse path"});
    }
    return recipe;
}

template <std::uint64_t DefaultSeed>
[[nodiscard]] inline std::string canonicalUri(
    const RecipeTemplate<DefaultSeed>& r, const RoomSpec& spec) {
    std::string out(spec.canonicalUri);
    out += "?version=1";
    out += "&seed=" + std::to_string(r.seed);
    out += "&density=" + uri_query::formatCanonicalFloat(r.featureDensity);
    if (r.explicitTier) {
        out += "&tier=";
        out += canonicalTierName(*r.explicitTier);
    }
    if (r.botanyOverride) out += "&botany=" + uri_query::formatCanonicalFloat(*r.botanyOverride);
    if (r.circuitOverride) out += "&circuit=" + uri_query::formatCanonicalFloat(*r.circuitOverride);
    out += "&warmth=" + uri_query::formatCanonicalFloat(r.warmth);
    out += "&curvature=" + uri_query::formatCanonicalFloat(r.organicCurvature);
    out += "&symmetry=" + uri_query::formatCanonicalFloat(r.symmetry);
    out += "&patina=" + uri_query::formatCanonicalFloat(r.patina);
    out += "&emission=" + uri_query::formatCanonicalFloat(r.emissiveActivity);
    out += "&morphology=" + std::to_string(r.morphologyComplexity);
    out += r.starfield ? "&starfield=1" : "&starfield=0";
    out += r.openFrontPortal ? "&portal=1" : "&portal=0";
    out += r.animate ? "&animate=1" : "&animate=0";
    out += r.breathing ? "&breathing=1" : "&breathing=0";
    out += r.pulse ? "&pulse=1" : "&pulse=0";
    out += "&wind=" + uri_query::formatCanonicalFloat(r.wind);
    out += "&intensity=" + uri_query::formatCanonicalFloat(r.intensity);
    out += "&speed=" + uri_query::formatCanonicalFloat(r.speed);
    if (r.pulsePath == PulsePath::PingPong) out += "&pulsepath=pingpong";
    return out;
}

template <std::uint64_t DefaultSeed>
inline void applyToRoom03b2Recipe(
    const RecipeTemplate<DefaultSeed>& src, room03b2::Recipe& dst) noexcept {
    dst.seed = src.seed;
    dst.featureDensity = src.featureDensity;
    dst.explicitTier = src.explicitTier;
    dst.botanyOverride = src.botanyOverride;
    dst.circuitOverride = src.circuitOverride;
    dst.warmth = src.warmth;
    dst.organicCurvature = src.organicCurvature;
    dst.symmetry = src.symmetry;
    dst.patina = src.patina;
    dst.emissiveActivity = src.emissiveActivity;
    dst.morphologyComplexity = src.morphologyComplexity;
    dst.starfield = src.starfield;
    dst.openFrontPortal = src.openFrontPortal;
    dst.animate = src.animate;
    dst.breathing = src.breathing;
    dst.pulse = src.pulse;
    dst.wind = src.wind;
    dst.intensity = src.intensity;
    dst.speed = src.speed;
    dst.pulsePath = src.pulsePath;
}

}  // namespace mdojo::sanctuary_room
