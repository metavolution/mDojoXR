#pragma once

#include <cstdint>

namespace mgfx::pbr {

struct SkinningPushConstants {
    std::uint32_t vertexCount = 0u;
    std::uint32_t jointOffset = 0u;
    std::uint32_t inVertexOffset = 0u;
    std::uint32_t outVertexOffset = 0u;
};
static_assert(sizeof(SkinningPushConstants) == 16,
              "SkinningPushConstants must match skinning.comp push_constant layout");

[[nodiscard]] inline constexpr SkinningPushConstants packSkinningPushConstants(
    std::uint32_t vertexCount,
    std::uint32_t jointOffset,
    std::uint32_t inVertexOffset,
    std::uint32_t outVertexOffset) noexcept {
    return SkinningPushConstants{
        vertexCount,
        jointOffset,
        inVertexOffset,
        outVertexOffset,
    };
}

[[nodiscard]] inline constexpr std::uint32_t computeSkinningDispatchGroups(
    std::uint32_t vertexCount) noexcept {
    return vertexCount > 0u ? (vertexCount + 255u) / 256u : 0u;
}

} // namespace mgfx::pbr
