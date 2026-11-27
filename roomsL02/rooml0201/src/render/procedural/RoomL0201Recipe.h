// Independent L01 room: rooml0201. Original room: room02s1.
#pragma once

#include <cstdint>
#include <string_view>

namespace mdojo::procedural {

// A fixed product scene, built by the existing dojo generator. Exact URI
// equality keeps arbitrary procedural rooms out of this qualified cohort.
inline constexpr std::uint32_t kRoomL0201RecipeRevision = 1;
inline constexpr std::string_view kRoomL0201FloorPolicy = "analytic-hex-rect-fwidth-v2";
inline constexpr std::string_view kRoomL0201Uri =
    "procedural://rooml0201?seed=42&decorationSeed=42&style=hangar&bays=6"
    "&perf=low&mode=lean&lights=off&dynamic=0&density=1";

[[nodiscard]] constexpr bool isRoomL0201(std::string_view path) noexcept {
    return path == kRoomL0201Uri;
}

// Product revision lives in the URI: the generic generator ignores this tag;
// Room02s2 preparation and evidence admission require exact equality.
inline constexpr std::string_view kRoom02s2Uri =
    "procedural://rooml0201?seed=42&decorationSeed=42&style=hangar&bays=6"
    "&perf=low&mode=lean&lights=off&dynamic=0&density=1&surfaces=baked-v3";
[[nodiscard]] constexpr bool isRoom02s2(std::string_view path) noexcept {
    return path == kRoom02s2Uri;
}
[[nodiscard]] constexpr bool isRoomL0201Family(std::string_view path) noexcept {
    return isRoomL0201(path) || isRoom02s2(path);
}
[[nodiscard]] constexpr bool isNamedRoomL0201(std::string_view name) noexcept {
    return name == "rooml0201" || name == "room02s2";
}
[[nodiscard]] constexpr std::string_view rooml0201Name(std::string_view path) noexcept {
    return isRoomL0201(path) ? "rooml0201" : isRoom02s2(path) ? "room02s2" : "";
}

// Copied only after successful native room adoption. The canonical URI plus
// recipe revision and APK digest bind generation; counts describe its output.
struct RoomL0201AdoptionFacts {
    std::uint64_t roomVertices = 0;
    std::uint64_t roomTriangles = 0;
    bool decorationsAdopted = false;
};

// Root product compatibility aliases for shared-host overlay compilation (Option D1).
inline constexpr std::uint32_t kRoom02sRecipeRevision = kRoomL0201RecipeRevision;
inline constexpr std::string_view kRoom02sFloorPolicy = kRoomL0201FloorPolicy;
inline constexpr std::string_view kRoom02s1Uri = kRoomL0201Uri;
[[nodiscard]] constexpr bool isRoom02s1(std::string_view path) noexcept {
    return isRoomL0201(path);
}
[[nodiscard]] constexpr bool isRoom02s(std::string_view path) noexcept {
    return isRoomL0201Family(path);
}
[[nodiscard]] constexpr bool isNamedRoom02s(std::string_view name) noexcept {
    return isNamedRoomL0201(name);
}
[[nodiscard]] constexpr std::string_view room02sName(std::string_view path) noexcept {
    return rooml0201Name(path);
}
using Room02sAdoptionFacts = RoomL0201AdoptionFacts;

} // namespace mdojo::procedural
