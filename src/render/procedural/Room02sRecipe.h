#pragma once

#include <cstdint>
#include <string_view>

namespace mdojo::procedural {

// A fixed product scene, built by the existing dojo generator. Exact URI
// equality keeps arbitrary procedural rooms out of this qualified cohort.
inline constexpr std::uint32_t kRoom02sRecipeRevision = 1;
inline constexpr std::string_view kRoom02sFloorPolicy = "analytic-hex-rect-fwidth-v2";
inline constexpr std::string_view kRoom02s1Uri =
    "procedural://dojo-room?seed=42&decorationSeed=42&style=hangar&bays=6"
    "&perf=low&mode=lean&lights=off&dynamic=0&density=1";

[[nodiscard]] constexpr bool isRoom02s1(std::string_view path) noexcept {
    return path == kRoom02s1Uri;
}

// Product revision lives in the URI: the generic generator ignores this tag;
// Room02s2 preparation and evidence admission require exact equality.
inline constexpr std::string_view kRoom02s2Uri =
    "procedural://dojo-room?seed=42&decorationSeed=42&style=hangar&bays=6"
    "&perf=low&mode=lean&lights=off&dynamic=0&density=1&surfaces=baked-v3";
[[nodiscard]] constexpr bool isRoom02s2(std::string_view path) noexcept {
    return path == kRoom02s2Uri;
}
[[nodiscard]] constexpr bool isRoom02s(std::string_view path) noexcept {
    return isRoom02s1(path) || isRoom02s2(path);
}
[[nodiscard]] constexpr bool isNamedRoom02s(std::string_view name) noexcept {
    return name == "room02s1" || name == "room02s2";
}
[[nodiscard]] constexpr std::string_view room02sName(std::string_view path) noexcept {
    return isRoom02s1(path) ? "room02s1" : isRoom02s2(path) ? "room02s2" : "";
}

// Copied only after successful native room adoption. The canonical URI plus
// recipe revision and APK digest bind generation; counts describe its output.
struct Room02sAdoptionFacts {
    std::uint64_t roomVertices = 0;
    std::uint64_t roomTriangles = 0;
    bool decorationsAdopted = false;
};

} // namespace mdojo::procedural
