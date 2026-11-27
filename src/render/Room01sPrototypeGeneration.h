#pragma once

#include <cstdint>
#include <string_view>

namespace mdojo {

inline constexpr std::string_view kRoom01sPrototypeGenerationSchema =
    "room01s-prototype-generation-v1";
inline constexpr std::uint32_t kRoom01sPrototypeGenerationRevision = 4;
inline constexpr std::string_view kRoom01sStaticSubmissionPolicy =
    "cached-eligible-opaque-world-bounds-v2";
inline constexpr std::string_view kRoom01sFloorGuidePolicy = "analytic-hex-rect-fwidth-v2";

[[nodiscard]] constexpr bool isRoom01sVisualWorkload(std::string_view room) noexcept {
    return room == "room01s" || room == "room01s3";
}

// Copied accepted-generation policies, not observed cache hits, shader traffic,
// draw counts or a performance result. Absence in older artifacts stays unknown.
struct Room01sPrototypeGeneration {
    std::uint32_t revision = 0;
    bool cacheEligibleOpaque = false;
    bool inlineUnlitMaterials = false;
    bool analyticUnlitGuides = false;

    [[nodiscard]] bool valid() const noexcept {
        return revision == kRoom01sPrototypeGenerationRevision &&
               cacheEligibleOpaque && inlineUnlitMaterials && analyticUnlitGuides;
    }
    bool operator==(const Room01sPrototypeGeneration&) const = default;
};

} // namespace mdojo
