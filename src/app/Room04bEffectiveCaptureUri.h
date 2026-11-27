#pragma once

#include <string_view>

#include "app/Proc2BRoomPolicy.h"

namespace mdojo {

// Effective capture identities carry the resolved tier and the exact
// canonical recipe spelling. Parsing/formatting may allocate; capture-stamp
// validation is noexcept and must fail closed if either operation fails.
[[nodiscard]] inline bool isRoom04bEffectiveCaptureUri(std::string_view uri) noexcept {
    try {
        const auto* descriptor = findProc2BModernRoomByUri(uri);
        std::optional<room03b2::Tier> tier;
        return descriptor && descriptor->extractExplicitTier(uri, tier) && tier &&
            descriptor->resolveCanonicalUri(uri) == uri;
    } catch (...) {
        return false;
    }
    return false;
}

} // namespace mdojo
