#pragma once

// UriQueryView.h — Zero-Allocation Deterministic Recipe URI Query & Scalar Grammar
//
// ─── ARCHITECTURAL & EDUCATIONAL OVERVIEW ──────────────────────────────────
// Procedural worlds in mDojoXR (`Procedural 2A`, `Procedural 2B`, `Flow`, and
// `Forest Opus`) configure deterministic seeds, tiers, densities, and biome
// parameters through canonical URI strings (`scheme://host?key=value&...`).
//
// Historically each room family duplicated its own `?`/`&`/`=` query-string
// tokenizer, duplicate-key tracker, `std::from_chars` numeric bounds check, and
// `std::to_chars` canonical float serializer. Centralizing those pure syntax
// primitives here keeps every room's own `Recipe` struct, host authority, and
// field defaults independent while guaranteeing:
//   1. Zero heap allocation during query-pair tokenization (`std::string_view`).
//   2. Strict rejection of malformed pairs (`?`, `?&`, `a==b`, `=v`, `k=`,
//      trailing `&`, unknown keys, or duplicate keys including field aliases).
//   3. Locale-independent, IEEE-754 finite numeric parsing (`-0.0f -> +0.0f`)
//      and round-trippable canonical serialization.
// ───────────────────────────────────────────────────────────────────────────

#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace mdojo::uri_query {

inline constexpr std::size_t kDefaultMaxUriLength = 1024;

struct QueryFieldDescriptor {
    std::string_view key{};
    std::array<std::string_view, 2> aliases{};
};

enum class QueryFailureKind : std::uint8_t {
    EmptyQuery,
    EmptyPair,
    MalformedPair,
    UnknownKey,
    DuplicateKey,
};

struct QueryParseFailure {
    QueryFailureKind kind = QueryFailureKind::MalformedPair;
    std::string_view token{};  // offending raw key or canonical field key
};

enum class BooleanStyle : std::uint8_t {
    OnOff,             // 1 | 0 | true | false | on | off | open | closed
    StrictOnOff,       // 1 | 0 | true | false | on | off
    OpenClosedHangar,  // 1 | 0 | true | false | open | closed | hangar
};

// Tokenizes `query` (the substring strictly after `?`) into at most one value
// per `QueryFieldDescriptor` slot, unifying aliases onto the same slot so
// `dark=0.2&cyber=0.4` is deterministically rejected as a duplicate field.
template <std::size_t N>
[[nodiscard]] inline std::expected<std::array<std::optional<std::string_view>, N>, QueryParseFailure>
parseQueryFields(std::string_view query, const std::array<QueryFieldDescriptor, N>& fields) noexcept {
    std::array<std::optional<std::string_view>, N> values{};
    if (query.empty()) {
        return std::unexpected(QueryParseFailure{QueryFailureKind::EmptyQuery, {}});
    }

    for (;;) {
        const auto amp = query.find('&');
        const auto pair = query.substr(0, amp);
        const auto eq = pair.find('=');
        if (eq == std::string_view::npos || eq == 0 || eq + 1 == pair.size() ||
            pair.find('=', eq + 1) != std::string_view::npos) {
            return std::unexpected(QueryParseFailure{QueryFailureKind::MalformedPair, pair});
        }

        const auto key = pair.substr(0, eq);
        std::size_t index = 0;
        for (; index < N; ++index) {
            const auto& f = fields[index];
            if (key == f.key ||
                (!f.aliases[0].empty() && key == f.aliases[0]) ||
                (!f.aliases[1].empty() && key == f.aliases[1])) {
                break;
            }
        }
        if (index == N) {
            return std::unexpected(QueryParseFailure{QueryFailureKind::UnknownKey, key});
        }
        if (values[index]) {
            return std::unexpected(QueryParseFailure{QueryFailureKind::DuplicateKey, fields[index].key});
        }
        values[index] = pair.substr(eq + 1);

        if (amp == std::string_view::npos) {
            break;
        }
        query.remove_prefix(amp + 1);
        if (query.empty()) {
            return std::unexpected(QueryParseFailure{QueryFailureKind::EmptyPair, {}});
        }
    }

    return values;
}

[[nodiscard]] inline bool parseFiniteFloat(
    std::string_view text, float& result, float minimum, float maximum) noexcept {
    const auto [end, ec] = std::from_chars(
        text.data(), text.data() + text.size(), result, std::chars_format::general);
    if (ec != std::errc{} || end != text.data() + text.size() ||
        !std::isfinite(result) || result < minimum || result > maximum) {
        return false;
    }
    if (result == 0.0f) {
        result = 0.0f;
    }
    return true;
}

template <typename Int>
[[nodiscard]] inline bool parseInteger(std::string_view text, Int& result) noexcept {
    if (text.empty()) return false;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), result);
    return ec == std::errc{} && end == text.data() + text.size();
}

template <typename Int>
[[nodiscard]] inline bool parseBoundedInteger(
    std::string_view text, Int& result, Int minimum, Int maximum) noexcept {
    Int parsed{};
    if (!parseInteger(text, parsed) || parsed < minimum || parsed > maximum) {
        return false;
    }
    result = parsed;
    return true;
}

[[nodiscard]] inline bool parseBoolean(
    std::string_view text, bool& result, BooleanStyle style = BooleanStyle::OnOff) noexcept {
    if (style == BooleanStyle::StrictOnOff) {
        if (text == "1" || text == "true" || text == "on") {
            result = true;
            return true;
        }
        if (text == "0" || text == "false" || text == "off") {
            result = false;
            return true;
        }
        return false;
    }
    const bool portal = (style == BooleanStyle::OpenClosedHangar);
    if (text == "1" || text == "true" || text == "open" ||
        (!portal && text == "on") || (portal && text == "hangar")) {
        result = true;
        return true;
    }
    if (text == "0" || text == "false" || text == "closed" || (!portal && text == "off")) {
        result = false;
        return true;
    }
    return false;
}

[[nodiscard]] inline std::string formatCanonicalFloat(float value) {
    if (value == 0.0f) {
        value = 0.0f;
    }
    std::array<char, 64> buffer{};
    const auto [end, ec] = std::to_chars(
        buffer.data(), buffer.data() + buffer.size(), value,
        std::chars_format::general, std::numeric_limits<float>::max_digits10);
    return ec == std::errc{} ? std::string(buffer.data(), end) : std::string{};
}

[[nodiscard]] inline std::string_view stripSchemePrefixCaseInsensitive(
    std::string_view text,
    std::string_view canonicalScheme,
    std::string_view lowercaseScheme) noexcept {
    if (text.starts_with(canonicalScheme)) return text.substr(canonicalScheme.size());
    if (text.starts_with(lowercaseScheme)) return text.substr(lowercaseScheme.size());
    return text;
}

}  // namespace mdojo::uri_query
