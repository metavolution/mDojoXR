#pragma once

// Room03mSelection — Digital Dojo v2 (`Room03m`).
// Uses the shared Procedural 2A fixed Mobile High / Direct4 / Quest3Panel policy
// (`Proc2AFixedRoomPolicy.h`) with 24-frame code-rain texture cycling.

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "app/Proc2AFixedRoomPolicy.h"

namespace mdojo {

inline constexpr std::string_view kRoom03mUri = "procedural2a://room03m/digital-dojo-v2";
// This is a Room03m panel study, not a new room or a canonical replacement.
inline constexpr std::string_view kRoom03mPanelStudyUri = "procedural2a://room03m/panel-study-v1";
// Versioned candidate keeps the original mirrored panel study intact.
inline constexpr std::string_view kRoom03mPanelStudyReadableUri = "procedural2a://room03m/panel-study-v2";
// Separate opt-in recipes preserve the accepted default and its exact URI.
inline constexpr std::array<std::string_view, 4> kRoom03mUris{
    kRoom03mUri,
    "procedural2a://room03m/digital-dojo-v2?cadence=2",
    "procedural2a://room03m/digital-dojo-v2?cadence=3",
    "procedural2a://room03m/digital-dojo-v2?cadence=4",
};
inline constexpr std::array<std::string_view, 4> kRoom03mStreamUris{
    "procedural2a://room03m/digital-dojo-v2?glyphs=stream",
    "procedural2a://room03m/digital-dojo-v2?cadence=2&glyphs=stream",
    "procedural2a://room03m/digital-dojo-v2?cadence=3&glyphs=stream",
    "procedural2a://room03m/digital-dojo-v2?cadence=4&glyphs=stream",
};
inline constexpr std::array<std::string_view, 2> kRoom03mCounterflowUris{
    "procedural2a://room03m/digital-dojo-v2?glyphs=stream&flow=alternating",
    "procedural2a://room03m/digital-dojo-v2?glyphs=stream&flow=seeded",
};

// Product selection stays independent of optional Procedural 2A targets.
enum class Room03mColumnFlow { Uniform, Alternating, Seeded };
enum class Room03mRecipeVariant { Legacy, PanelStudy, PanelStudyReadable };

struct Room03mResolvedSelection {
    // This view always refers to a static canonical URI, never the caller's input.
    std::string_view canonicalUri;
    std::uint32_t cycleMultiplier;
    bool followStream;
    Room03mColumnFlow columnFlow = Room03mColumnFlow::Uniform;
    Room03mRecipeVariant variant = Room03mRecipeVariant::Legacy;
};

// The finite table rejects extra, duplicate and noncanonical query parameters.
[[nodiscard]] inline constexpr std::optional<Room03mResolvedSelection>
lookupRoom03mSelection(std::string_view uri) noexcept {
    if (uri == "room03m") return Room03mResolvedSelection{kRoom03mUris[0], 1, false};
    if (uri == kRoom03mPanelStudyUri)
        return Room03mResolvedSelection{kRoom03mPanelStudyUri, 1, true,
                                        Room03mColumnFlow::Uniform,
                                        Room03mRecipeVariant::PanelStudy};
    if (uri == kRoom03mPanelStudyReadableUri)
        return Room03mResolvedSelection{kRoom03mPanelStudyReadableUri, 1, true,
                                        Room03mColumnFlow::Uniform,
                                        Room03mRecipeVariant::PanelStudyReadable};
    for (std::size_t i = 0; i < kRoom03mUris.size(); ++i) {
        const auto multiplier = static_cast<std::uint32_t>(i + 1);
        if (uri == kRoom03mUris[i])
            return Room03mResolvedSelection{kRoom03mUris[i], multiplier, false};
        if (uri == kRoom03mStreamUris[i])
            return Room03mResolvedSelection{kRoom03mStreamUris[i], multiplier, true};
    }
    if (uri == kRoom03mCounterflowUris[0])
        return Room03mResolvedSelection{kRoom03mCounterflowUris[0], 1, true,
                                        Room03mColumnFlow::Alternating};
    if (uri == kRoom03mCounterflowUris[1])
        return Room03mResolvedSelection{kRoom03mCounterflowUris[1], 1, true,
                                        Room03mColumnFlow::Seeded};
    return std::nullopt;
}

// Zero means unsupported.
inline constexpr std::uint32_t room03mCycleMultiplier(std::string_view uri) noexcept {
    const auto selection = lookupRoom03mSelection(uri);
    return selection ? selection->cycleMultiplier : 0;
}

inline constexpr bool room03mGlyphsFollowStream(std::string_view uri) noexcept {
    const auto selection = lookupRoom03mSelection(uri);
    return selection && selection->followStream;
}

inline constexpr Proc2AFixedRoomDescriptor kRoom03mPolicyDescriptor{
    .roomToken = "room03m",
    .uriPrefix = "procedural2a://room03m",
    .canonicalUri = kRoom03mUri,
    .unknownRecipeError = "unknown fixed Room03m recipe",
    .policyError = "Room03m requires its fixed Mobile High/Direct4/native-panel policy",
    .animatedDojo = false,
    .visualStars = false,
    .pinStarAndNebulaCounts = false,
    .pinnedStarCount = 0,
};

// Recognize the whole family so unsupported variants cannot fall through to GLB loading.
inline bool isRoom03m(std::string_view s) noexcept {
    return matchesProc2AFixedRoomPrefix(s, kRoom03mPolicyDescriptor);
}
inline std::string resolveRoom03m(std::string_view s) {
    const auto selection = lookupRoom03mSelection(s);
    if (!selection) throw std::invalid_argument(kRoom03mPolicyDescriptor.unknownRecipeError);
    return std::string(selection->canonicalUri);
}
inline void applyRoom03mSelection(AppOptions& o, std::string_view uri) {
    const auto selection = lookupRoom03mSelection(uri);
    if (!selection) throw std::invalid_argument(kRoom03mPolicyDescriptor.unknownRecipeError);
    auto descriptor = kRoom03mPolicyDescriptor;
    descriptor.canonicalUri = selection->canonicalUri;
    applyProc2AFixedRoomSelection(o, selection->canonicalUri, descriptor);
}
inline void validateRoom03mSelection(const AppOptions& o) {
    if (!isRoom03m(o.roomAsset)) return;
    const auto selection = lookupRoom03mSelection(o.roomAsset);
    if (!selection) throw std::invalid_argument(kRoom03mPolicyDescriptor.unknownRecipeError);
    auto descriptor = kRoom03mPolicyDescriptor;
    descriptor.canonicalUri = selection->canonicalUri;
    validateProc2AFixedRoomSelection(o, true, descriptor);
}

}  // namespace mdojo
