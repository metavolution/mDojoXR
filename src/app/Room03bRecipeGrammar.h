#pragma once

// Room03B's bounded, renderer-independent launch grammar. Invalid or out-of-range
// values are rejected; no partial numeric parsing, escaping, or clamping occurs.
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <expected>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace mdojo::room03b {

inline constexpr std::string_view kCanonicalUri = "procedural2B://room03b";
inline constexpr std::size_t kMaxRecipeLength = 1024;

enum class WorldKind : std::uint8_t {
    ZenBotanicalDojo, JediCyberTemple, SithCyberTemple,
    BioCyberBlend, RetroHangar, ForestLichtung,
};
enum class Tier : std::uint8_t { Med, High };

struct Recipe {
    WorldKind worldKind = WorldKind::ZenBotanicalDojo;
    std::uint64_t seed = 0x2B00D0102026ull;
    float featureDensity = 1.0f;
    float darkSideAlignment = 0.0f;
    bool starfield = true;
    bool openFrontPortal = false;
    std::uint32_t seedCandidates = 1u;
    std::optional<float> circuitOverride{};
    std::optional<float> botanyOverride{};
    std::optional<Tier> explicitTier{};
};
struct Error { std::string message; };

struct VariantDescriptor {
    std::string_view name;
    std::string_view alias;
    WorldKind kind;
    float defaultDark;
};
inline constexpr std::array<VariantDescriptor, 6> kVariantDescriptors{{
    {"zen", "dojo", WorldKind::ZenBotanicalDojo, 0.0f},
    {"jedi", "shaolin", WorldKind::JediCyberTemple, 0.0f},
    {"sith", "obsidian", WorldKind::SithCyberTemple, 1.0f},
    {"biocyber", "temple", WorldKind::BioCyberBlend, 0.45f},
    {"hangar", "starship", WorldKind::RetroHangar, 0.0f},
    {"forest", "lichtung", WorldKind::ForestLichtung, 0.0f},
}};
inline constexpr auto kVariants = [] {
    std::array<std::string_view, kVariantDescriptors.size()> names{};
    for (std::size_t i = 0; i < names.size(); ++i) names[i] = kVariantDescriptors[i].name;
    return names;
}();

// One descriptor per semantic field: aliases share a duplicate-detection slot,
// and this order is also the stable canonical serialization order.
enum class FieldKind : std::uint8_t {
    World, Seed, Density, Tier, Dark, Starfield, Portal, Circuit, Botany, Candidates
};
struct FieldDescriptor {
    std::string_view key;
    std::array<std::string_view, 2> aliases;
    FieldKind kind;
    float minimum;
    float maximum;
};
inline constexpr std::array<FieldDescriptor, 10> kFields{{
    {"world", {}, FieldKind::World, 0, 0},
    {"seed", {}, FieldKind::Seed, 0, 0},
    {"density", {}, FieldKind::Density, 0.1f, 2.0f},
    {"tier", {}, FieldKind::Tier, 0, 0},
    {"dark", {"alignment", "cyber"}, FieldKind::Dark, 0.0f, 1.0f},
    {"starfield", {"nebula", "skylight"}, FieldKind::Starfield, 0, 0},
    {"portal", {}, FieldKind::Portal, 0, 0},
    {"circuit", {}, FieldKind::Circuit, 0.0f, 1.0f},
    {"botany", {}, FieldKind::Botany, 0.0f, 1.0f},
    {"candidates", {"tournament", {}}, FieldKind::Candidates, 1, 8},
}};

namespace detail {
[[nodiscard]] inline const VariantDescriptor* variant(std::string_view text) noexcept {
    for (const auto& v : kVariantDescriptors)
        if (text == v.name || text == v.alias) return &v;
    return nullptr;
}
[[nodiscard]] inline const VariantDescriptor* variant(WorldKind kind) noexcept {
    for (const auto& v : kVariantDescriptors) if (v.kind == kind) return &v;
    return nullptr;
}
[[nodiscard]] inline bool familyPath(std::string_view path) noexcept {
    return path == "room03b" || path == "room03B" ||
           path.starts_with("room03b-") || path.starts_with("room03B-");
}
[[nodiscard]] inline std::string_view stripScheme(std::string_view text) noexcept {
    constexpr std::string_view upper = "procedural2B://";
    constexpr std::string_view lower = "procedural2b://";
    if (text.starts_with(upper)) return text.substr(upper.size());
    if (text.starts_with(lower)) return text.substr(lower.size());
    return text;
}
[[nodiscard]] inline bool number(std::string_view text, float& result, float lo, float hi) noexcept {
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), result,
                                           std::chars_format::general);
    if (ec != std::errc{} || end != text.data() + text.size() ||
        !std::isfinite(result) || result < lo || result > hi) return false;
    if (result == 0.0f) result = 0.0f;
    return true;
}
template <typename T>
[[nodiscard]] inline bool integer(std::string_view text, T& result) noexcept {
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), result);
    return ec == std::errc{} && end == text.data() + text.size();
}
[[nodiscard]] inline bool boolean(std::string_view text, bool& result, bool portal) noexcept {
    if (text == "1" || text == "true" || text == "open" ||
        (!portal && text == "on") || (portal && text == "hangar")) {
        result = true; return true;
    }
    if (text == "0" || text == "false" || text == "closed" || (!portal && text == "off")) {
        result = false; return true;
    }
    return false;
}
[[nodiscard]] inline std::string formatFloat(float value) {
    // Normalize signed zero, and use a locale-independent, round-trippable form.
    if (value == 0.0f) value = 0.0f;
    std::array<char, 64> buffer{};
    const auto [end, ec] = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value,
                                         std::chars_format::general,
                                         std::numeric_limits<float>::max_digits10);
    return ec == std::errc{} ? std::string(buffer.data(), end) : std::string{};
}
} // namespace detail

// Routing accepts malformed family members so parse can report their errors.
// Bare variants are deliberately reserved for the dedicated recipe input.
[[nodiscard]] inline bool isRoomToken(std::string_view text) noexcept {
    // The entire scheme belongs to this parser, including malformed/unknown hosts.
    // Otherwise an invalid recipe could fall through to ordinary asset fallback.
    if (text.starts_with("procedural2B://") || text.starts_with("procedural2b://")) return true;
    const auto path = detail::stripScheme(text.substr(0, text.find('?')));
    if (detail::familyPath(path)) return true;
    // Route unsupported path, fragment and port syntax to the parser as errors.
    if (path.size() <= 7 || (path.substr(0, 7) != "room03b" && path.substr(0, 7) != "room03B"))
        return false;
    return path[7] == '/' || path[7] == '#' || path[7] == ':';
}

[[nodiscard]] inline std::expected<Recipe, Error> parse(std::string_view text) {
    if (text.empty() || text.size() > kMaxRecipeLength)
        return std::unexpected(Error{"empty or oversized Room03B recipe"});
    const auto q = text.find('?');
    auto path = text.substr(0, q);
    const bool hasScheme = path.starts_with("procedural2B://") || path.starts_with("procedural2b://");
    path = detail::stripScheme(path);
    const VariantDescriptor* shorthand = nullptr;
    if (path == "room03b" || path == "room03B") {
        // Default world.
    } else if (detail::familyPath(path)) {
        shorthand = detail::variant(path.substr(8));
        if (!shorthand) return std::unexpected(Error{"unknown Room03B variant"});
    } else if (!hasScheme && (shorthand = detail::variant(path))) {
        // Bare aliases are accepted by dedicated recipe inputs, not family routing.
    } else {
        return std::unexpected(Error{"invalid Room03B host or variant"});
    }

    std::array<std::optional<std::string_view>, kFields.size()> values{};
    if (q != std::string_view::npos) {
        auto query = text.substr(q + 1);
        if (query.empty()) return std::unexpected(Error{"empty Room03B query"});
        while (true) {
            const auto amp = query.find('&');
            const auto pair = query.substr(0, amp);
            const auto eq = pair.find('=');
            if (eq == std::string_view::npos || eq == 0 || eq + 1 == pair.size() ||
                pair.find('=', eq + 1) != std::string_view::npos)
                return std::unexpected(Error{"malformed Room03B query pair"});
            const auto key = pair.substr(0, eq);
            std::size_t i = 0;
            for (; i < kFields.size(); ++i) {
                const auto& f = kFields[i];
                if (key == f.key || key == f.aliases[0] || key == f.aliases[1]) break;
            }
            if (i == kFields.size()) return std::unexpected(Error{"unknown Room03B key: " + std::string(key)});
            if (values[i]) return std::unexpected(Error{"duplicate Room03B key: " + std::string(kFields[i].key)});
            values[i] = pair.substr(eq + 1);
            if (amp == std::string_view::npos) break;
            query.remove_prefix(amp + 1);
            if (query.empty()) return std::unexpected(Error{"empty Room03B query pair"});
        }
    }

    Recipe recipe{};
    const VariantDescriptor* selected = shorthand ? shorthand : &kVariantDescriptors[0];
    bool explicitWorld = false;
    for (std::size_t i = 0; i < kFields.size(); ++i) {
        if (kFields[i].kind == FieldKind::World && values[i]) {
            selected = detail::variant(*values[i]);
            if (!selected) return std::unexpected(Error{"unknown Room03B world"});
            explicitWorld = true;
        }
    }
    recipe.worldKind = selected->kind;
    recipe.darkSideAlignment = selected->defaultDark;
    bool explicitStarfield = false;
    bool explicitDark = false;
    for (std::size_t i = 0; i < kFields.size(); ++i) {
        if (!values[i]) continue;
        const auto& f = kFields[i];
        const auto value = *values[i];
        bool valid = true;
        float scalar = 0.0f;
        switch (f.kind) {
        case FieldKind::World: break;
        case FieldKind::Seed: valid = detail::integer(value, recipe.seed); break;
        case FieldKind::Density: valid = detail::number(value, recipe.featureDensity, f.minimum, f.maximum); break;
        case FieldKind::Dark:
            explicitDark = true;
            valid = detail::number(value, recipe.darkSideAlignment, f.minimum, f.maximum); break;
        case FieldKind::Starfield:
            explicitStarfield = true;
            valid = detail::boolean(value, recipe.starfield, false); break;
        case FieldKind::Portal: valid = detail::boolean(value, recipe.openFrontPortal, true); break;
        case FieldKind::Circuit:
            valid = detail::number(value, scalar, f.minimum, f.maximum);
            if (valid) recipe.circuitOverride = scalar;
            break;
        case FieldKind::Botany:
            valid = detail::number(value, scalar, f.minimum, f.maximum);
            if (valid) recipe.botanyOverride = scalar;
            break;
        case FieldKind::Candidates:
            valid = detail::integer(value, recipe.seedCandidates) &&
                    recipe.seedCandidates >= static_cast<std::uint32_t>(f.minimum) &&
                    recipe.seedCandidates <= static_cast<std::uint32_t>(f.maximum);
            break;
        case FieldKind::Tier:
            if (value == "med" || value == "mobile") recipe.explicitTier = Tier::Med;
            else if (value == "high" || value == "desktop") recipe.explicitTier = Tier::High;
            else valid = false; // Low is not supported.
            break;
        }
        if (!valid) return std::unexpected(Error{"invalid Room03B value for " + std::string(f.key)});
    }
    // Preserve the legacy dark-only shorthand only for the implicit default world.
    if (explicitDark && !explicitWorld && !shorthand &&
        recipe.worldKind == WorldKind::ZenBotanicalDojo)
        recipe.worldKind = WorldKind::BioCyberBlend;
    // An explicit starfield value wins over the portal's implied default.
    if (recipe.openFrontPortal && !explicitStarfield) recipe.starfield = true;
    return recipe;
}

[[nodiscard]] inline std::string canonicalUri(const Recipe& recipe) {
    std::string result(kCanonicalUri);
    bool first = true;
    for (const auto& f : kFields) {
        std::string value;
        switch (f.kind) {
        case FieldKind::World:
            if (const auto* v = detail::variant(recipe.worldKind)) value = v->name;
            break;
        case FieldKind::Seed: value = std::to_string(recipe.seed); break;
        case FieldKind::Density: value = detail::formatFloat(recipe.featureDensity); break;
        case FieldKind::Tier:
            if (recipe.explicitTier) value = *recipe.explicitTier == Tier::Med ? "med" : "high";
            break;
        case FieldKind::Dark: value = detail::formatFloat(recipe.darkSideAlignment); break;
        case FieldKind::Starfield: value = recipe.starfield ? "1" : "0"; break;
        case FieldKind::Portal: value = recipe.openFrontPortal ? "1" : "0"; break;
        case FieldKind::Circuit:
            if (recipe.circuitOverride) value = detail::formatFloat(*recipe.circuitOverride);
            break;
        case FieldKind::Botany:
            if (recipe.botanyOverride) value = detail::formatFloat(*recipe.botanyOverride);
            break;
        case FieldKind::Candidates: value = std::to_string(recipe.seedCandidates); break;
        }
        if (value.empty()) continue;
        result += first ? '?' : '&';
        first = false;
        result += f.key;
        result += '=';
        result += value;
    }
    return result;
}

[[nodiscard]] inline bool isValidLaunchToken(std::string_view text) {
    return parse(text).has_value();
}

inline void pinRecipe(Recipe& recipe, Tier tier) noexcept {
    recipe.seedCandidates = 1u;
    recipe.explicitTier = tier;
}

} // namespace mdojo::room03b
