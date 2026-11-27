#pragma once

#include <cstdint>
#include <string_view>

namespace mdojo {

// Cold product content selection, independent of the direct/composite recipe.
// Reference retains the existing room; Lean is an explicit development candidate.
enum class Room01sContent : std::uint8_t {
    Reference,
    Lean,
    Lean8, // room01s1 preserves this palette; room01s2/3 use current reference-guided paint.
};

inline constexpr std::uint32_t kRoom01sLean8ContentRevision = 8;
inline constexpr std::uint32_t kRoom01sLeanContentRevision = 10;

[[nodiscard]] constexpr bool isRoom01sLean(Room01sContent content) noexcept {
    return content == Room01sContent::Lean || content == Room01sContent::Lean8;
}

// Shared by floor construction and draw policy; both must agree on the
// dedicated guide shader's supported per-draw payload.
[[nodiscard]] constexpr bool usesRoom01s3AnalyticFloor(
    bool prototype3, Room01sContent content) noexcept {
    return prototype3 && isRoom01sLean(content);
}

[[nodiscard]] constexpr std::uint32_t room01sLeanContentRevision(Room01sContent content) noexcept {
    return content == Room01sContent::Lean8 ? kRoom01sLean8ContentRevision
        : content == Room01sContent::Lean ? kRoom01sLeanContentRevision : 0;
}
inline constexpr std::uint32_t kRoom01sLeanFloorGuideCount = 4;
inline constexpr std::uint32_t kRoom01sLeanRoomMaterialCount = 5;
inline constexpr std::uint32_t kRoom01sSpatialPartitionRevision = 1;
inline constexpr std::uint32_t kRoom01sSpatialPartitionMeshCount = 3;
inline constexpr std::uint32_t kRoom01sSpatialPartitionChunkCount = 47;

// CPU preparation facts, copied through native adoption before visual publication.
struct Room01sLeanMaterialFacts {
    std::uint32_t materialCount = 0;
    std::uint32_t bakedVertices = 0;
    std::uint32_t spatialPartitionRevision = 0;
    std::uint32_t spatialPartitionMeshCount = 0;
    std::uint32_t spatialPartitionChunkCount = 0;
};

[[nodiscard]] constexpr std::string_view room01sContentName(Room01sContent content) noexcept {
    switch (content) {
        case Room01sContent::Reference: return "reference";
        case Room01sContent::Lean8:
        case Room01sContent::Lean: return "lean";
    }
    return "invalid";
}

[[nodiscard]] inline bool parseRoom01sContent(
    std::string_view text, Room01sContent& out) noexcept {
    if (text == "reference") out = Room01sContent::Reference;
    else if (text == "lean") out = Room01sContent::Lean;
    else return false;
    return true;
}

} // namespace mdojo
