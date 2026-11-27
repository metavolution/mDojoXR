#pragma once

// Room03B2 is a separate, renderer-independent recipe contract. Numeric and
// boolean primitives are shared with Room03B; its accepted syntax is unchanged.
#include <array>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>

#include "app/Room03bRecipeGrammar.h"

namespace mdojo::room03b2 {

inline constexpr std::string_view kCanonicalUri = "procedural2B://room03b2";
inline constexpr std::string_view kRecipeVersion = "mdojoxr.room03b2.recipe.v1";
inline constexpr std::size_t kMaxRecipeLength = room03b::kMaxRecipeLength;
using WorldKind = room03b::WorldKind;
enum class Tier : std::uint8_t { Low, Med, High };
enum class PulsePath : std::uint8_t { Loop, PingPong };
struct Error { std::string message; };

struct Recipe {
    WorldKind worldKind = WorldKind::ZenBotanicalDojo;
    std::uint64_t seed = 0x2B00D0102026ull;
    float featureDensity = 1.0f;
    std::optional<Tier> explicitTier{}; // absent = select for the host
    std::optional<float> botanyOverride{};
    std::optional<float> circuitOverride{};
    float warmth = 0.5f;
    float organicCurvature = 0.5f;
    float symmetry = 0.5f;
    float patina = 0.5f;
    float emissiveActivity = 0.5f;
    std::uint32_t morphologyComplexity = 1u;
    bool starfield = true;
    bool openFrontPortal = false;
    // Requested initial values for presentation controls. Changing these on a
    // resident generation is a hot operation when the resources admit it.
    bool animate = true;
    bool breathing = true;
    bool pulse = true;
    float wind = 0.25f;
    float intensity = 1.0f;
    float speed = 1.0f;
    PulsePath pulsePath = PulsePath::Loop;
};

inline constexpr std::array<std::string_view, 4> kVariants{{"zen", "biocyber", "hangar", "forest"}};

namespace detail {
[[nodiscard]] inline const room03b::VariantDescriptor* variant(std::string_view text) noexcept {
    const auto* v = room03b::detail::variant(text);
    if (!v || v->kind == WorldKind::JediCyberTemple || v->kind == WorldKind::SithCyberTemple) return nullptr;
    return v;
}
[[nodiscard]] inline bool boolean(std::string_view text, bool& result) noexcept {
    if (text == "1" || text == "true" || text == "on") { result = true; return true; }
    if (text == "0" || text == "false" || text == "off") { result = false; return true; }
    return false;
}
} // namespace detail

// Route malformed suffixes for the Room03B2 host to this parser, while leaving
// the existing Room03B host and other procedural2B hosts to their own routing.
[[nodiscard]] inline bool isRoomToken(std::string_view text) noexcept {
    const auto path = room03b::detail::stripScheme(text.substr(0, text.find('?')));
    constexpr std::string_view lower = "room03b2";
    constexpr std::string_view upper = "room03B2";
    return path.starts_with(lower) || path.starts_with(upper);
}

[[nodiscard]] inline std::expected<Recipe, Error> parse(std::string_view text) {
    if (text.empty() || text.size() > kMaxRecipeLength)
        return std::unexpected(Error{"empty or oversized Room03B2 recipe"});
    const auto q = text.find('?');
    const auto path = room03b::detail::stripScheme(text.substr(0, q));
    if (path != "room03b2" && path != "room03B2")
        return std::unexpected(Error{"invalid Room03B2 host"});

    constexpr std::array<std::string_view, 22> keys{{
        "version", "world", "seed", "density", "tier", "botany", "circuit",
        "warmth", "curvature", "symmetry", "patina", "emission", "morphology",
        "starfield", "portal", "animate", "breathing", "pulse", "wind", "intensity", "speed", "pulsepath"
    }};
    std::array<std::optional<std::string_view>, keys.size()> values{};
    if (q != std::string_view::npos) {
        auto query = text.substr(q + 1);
        if (query.empty()) return std::unexpected(Error{"empty Room03B2 query"});
        for (;;) {
            const auto amp = query.find('&');
            const auto pair = query.substr(0, amp);
            const auto eq = pair.find('=');
            if (eq == std::string_view::npos || eq == 0 || eq + 1 == pair.size() ||
                pair.find('=', eq + 1) != std::string_view::npos)
                return std::unexpected(Error{"malformed Room03B2 query pair"});
            const auto key = pair.substr(0, eq);
            std::size_t index = 0;
            for (; index < keys.size(); ++index) if (keys[index] == key) break;
            if (index == keys.size())
                return std::unexpected(Error{"unknown Room03B2 key: " + std::string(key)});
            if (values[index]) return std::unexpected(Error{"duplicate Room03B2 key: " + std::string(key)});
            values[index] = pair.substr(eq + 1);
            if (amp == std::string_view::npos) break;
            query.remove_prefix(amp + 1);
            if (query.empty()) return std::unexpected(Error{"empty Room03B2 query pair"});
        }
    }

    Recipe recipe;
    if (values[0] && *values[0] != "1") return std::unexpected(Error{"unsupported Room03B2 recipe version"});
    if (values[1]) {
        const auto* v = detail::variant(*values[1]);
        if (!v) return std::unexpected(Error{"unknown Room03B2 world"});
        recipe.worldKind = v->kind;
    }
    if (values[2] && !room03b::detail::integer(*values[2], recipe.seed))
        return std::unexpected(Error{"invalid Room03B2 seed"});
    if (values[3] && !room03b::detail::number(*values[3], recipe.featureDensity, 0.0f, 2.0f))
        return std::unexpected(Error{"invalid Room03B2 density"});
    if (values[4]) {
        if (*values[4] == "low") recipe.explicitTier = Tier::Low;
        else if (*values[4] == "med" || *values[4] == "mobile") recipe.explicitTier = Tier::Med;
        else if (*values[4] == "high" || *values[4] == "desktop") recipe.explicitTier = Tier::High;
        else return std::unexpected(Error{"invalid Room03B2 tier"});
    }
    auto scalar = [&](std::size_t index, std::optional<float>& target) {
        if (!values[index]) return true;
        float value = 0.0f;
        if (!room03b::detail::number(*values[index], value, 0.0f, 1.0f)) return false;
        target = value;
        return true;
    };
    if (!scalar(5, recipe.botanyOverride) || !scalar(6, recipe.circuitOverride))
        return std::unexpected(Error{"invalid Room03B2 botany or circuit override"});
    if ((values[7] && !room03b::detail::number(*values[7], recipe.warmth, 0.0f, 1.0f)) ||
        (values[8] && !room03b::detail::number(*values[8], recipe.organicCurvature, 0.0f, 1.0f)) ||
        (values[9] && !room03b::detail::number(*values[9], recipe.symmetry, 0.0f, 1.0f)) ||
        (values[10] && !room03b::detail::number(*values[10], recipe.patina, 0.0f, 1.0f)) ||
        (values[11] && !room03b::detail::number(*values[11], recipe.emissiveActivity, 0.0f, 1.0f)))
        return std::unexpected(Error{"invalid Room03B2 appearance control"});
    if (values[12] && (!room03b::detail::integer(*values[12], recipe.morphologyComplexity) ||
                       recipe.morphologyComplexity > 2u))
        return std::unexpected(Error{"invalid Room03B2 morphology"});
    if ((values[13] && !detail::boolean(*values[13], recipe.starfield)) ||
        (values[14] && !detail::boolean(*values[14], recipe.openFrontPortal)) ||
        (values[15] && !detail::boolean(*values[15], recipe.animate)) ||
        (values[16] && !detail::boolean(*values[16], recipe.breathing)) ||
        (values[17] && !detail::boolean(*values[17], recipe.pulse)))
        return std::unexpected(Error{"invalid Room03B2 boolean"});
    if (values[18] && !room03b::detail::number(*values[18], recipe.wind, 0.0f, 1.0f))
        return std::unexpected(Error{"invalid Room03B2 wind"});
    if ((values[19] && !room03b::detail::number(*values[19], recipe.intensity, 0.0f, 2.0f)) ||
        (values[20] && !room03b::detail::number(*values[20], recipe.speed, 0.0f, 2.0f)))
        return std::unexpected(Error{"invalid Room03B2 intensity or speed"});
    if (values[21]) {
        if (*values[21] == "loop") recipe.pulsePath = PulsePath::Loop;
        else if (*values[21] == "pingpong") recipe.pulsePath = PulsePath::PingPong;
        else return std::unexpected(Error{"invalid Room03B2 pulse path"});
    }
    return recipe;
}

[[nodiscard]] inline std::string canonicalUri(const Recipe& r) {
    const auto* world = room03b::detail::variant(r.worldKind);
    std::string out(kCanonicalUri);
    out += "?version=1&world=";
    if (world) out += world->name;
    out += "&seed=" + std::to_string(r.seed);
    out += "&density=" + room03b::detail::formatFloat(r.featureDensity);
    if (r.explicitTier) {
        out += "&tier=";
        switch (*r.explicitTier) {
        case Tier::Low: out += "low"; break;
        case Tier::Med: out += "med"; break;
        case Tier::High: out += "high"; break;
        }
    }
    if (r.botanyOverride) out += "&botany=" + room03b::detail::formatFloat(*r.botanyOverride);
    if (r.circuitOverride) out += "&circuit=" + room03b::detail::formatFloat(*r.circuitOverride);
    out += "&warmth=" + room03b::detail::formatFloat(r.warmth);
    out += "&curvature=" + room03b::detail::formatFloat(r.organicCurvature);
    out += "&symmetry=" + room03b::detail::formatFloat(r.symmetry);
    out += "&patina=" + room03b::detail::formatFloat(r.patina);
    out += "&emission=" + room03b::detail::formatFloat(r.emissiveActivity);
    out += "&morphology=" + std::to_string(r.morphologyComplexity);
    out += r.starfield ? "&starfield=1" : "&starfield=0";
    out += r.openFrontPortal ? "&portal=1" : "&portal=0";
    out += r.animate ? "&animate=1" : "&animate=0";
    out += r.breathing ? "&breathing=1" : "&breathing=0";
    out += r.pulse ? "&pulse=1" : "&pulse=0";
    out += "&wind=" + room03b::detail::formatFloat(r.wind);
    out += "&intensity=" + room03b::detail::formatFloat(r.intensity);
    out += "&speed=" + room03b::detail::formatFloat(r.speed);
    // Omit the default so existing recipes and provenance identities stay exact.
    if (r.pulsePath == PulsePath::PingPong) out += "&pulsepath=pingpong";
    return out;
}

} // namespace mdojo::room03b2
