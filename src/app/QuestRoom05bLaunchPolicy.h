#pragma once

#include <string>
#include <string_view>
#include <utility>

#include "app/Room05bSelection.h"

namespace mdojo {

struct QuestRoom05bLaunchSelection {
    bool valid = false;
    bool selected = false;
    // Own the canonical URI after the Android intent's UTF buffer is released.
    std::string canonicalUri;
};

// Only a full URI selects this product room. The legacy bare token retains
// its existing meaning, and Room05c's separate extra cannot select or modify it.
[[nodiscard]] inline QuestRoom05bLaunchSelection resolveQuestRoom05bLaunch(
    std::string_view selector, bool room05cExtraPresent) {
    if (!room05b::isRoomToken(selector)) return {!room05cExtraPresent, false, {}};
    if (room05cExtraPresent || selector.size() > room03b::kMaxRecipeLength) return {};
    const auto parsed = room05b::parse(selector);
    if (!parsed) return {};
    return {true, true, room05b::canonicalUri(*parsed)};
}

} // namespace mdojo
