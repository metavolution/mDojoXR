#pragma once

#include <string>
#include <string_view>
#include <utility>

#include "app/Room05cSelection.h"

namespace mdojo {

inline constexpr std::string_view kQuestRoom05cFlowSelector = "room05c-flow";
inline constexpr std::size_t kQuestRoom05cRecipeMaxBytes = room03b::kMaxRecipeLength;

struct QuestRoom05cLaunchSelection {
    bool valid = false;
    bool selected = false;
    // Own the canonical URI: JNI strings and caller buffers are temporary.
    std::string canonicalUri;
};

// The caller supplies the room token only for this explicit route. An extra is
// never enough to select the room, and two supplied URIs must agree after
// canonicalization. All parsing is the same grammar used by the presenter.
[[nodiscard]] inline QuestRoom05cLaunchSelection resolveQuestRoom05cLaunch(
    std::string_view selector, bool extraPresent, bool extraIsString,
    std::string_view extra) {
    const bool named = selector == kQuestRoom05cFlowSelector;
    const bool uri = room05c::isRoomToken(selector);
    if (!named && !uri) return {!extraPresent, false, {}};
    if (selector.size() > kQuestRoom05cRecipeMaxBytes ||
        (extraPresent && (!extraIsString || extra.size() > kQuestRoom05cRecipeMaxBytes)))
        return {};
    const auto selected = room05c::parse(named ? room05c::kCanonicalUri : selector);
    if (!selected) return {};
    std::string canonical = room05c::canonicalUri(*selected);
    if (extraPresent) {
        const auto parsedExtra = room05c::parse(extra);
        if (!parsedExtra) return {};
        auto canonicalExtra = room05c::canonicalUri(*parsedExtra);
        if (uri && canonical != canonicalExtra) return {};
        canonical = std::move(canonicalExtra);
    }
    return {true, true, std::move(canonical)};
}

} // namespace mdojo
