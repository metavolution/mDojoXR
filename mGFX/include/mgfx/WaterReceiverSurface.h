#pragma once

#include "mgfx/NativeBufferReadView.h"
#include "mgfx/MeshLightingContract.h"
#include "mgfx/OpaqueSceneCapturePolicy.h"
#include "mgfx/math/Types.h"
#include <array>
#include <cmath>
#include <cstdint>
#include <cstddef>
#include <string>

namespace mgfx {

// Selected renderer-local geometry, never an import or a producer execution
// request. The bridge attests a cell-local XZ triangulation of WaterVertex
// records (12 uint words); cut cells have twelve indices, regular cells six.
// Only final, successfully selected draws may be offered to the opaque receiver.
struct WaterReceiverSurface {
    NativeBufferReadView vertices;
    NativeBufferReadView indices;
    std::string vertexResourceName;
    std::string indexResourceName;
    math::vec4 grid{}; // world X/Z origin and positive X/Z sample spacing
    std::uint32_t nx = 0, nz = 0;
    std::uint32_t indicesPerCell = 0;
    std::uint32_t vertexCount = 0, indexCount = 0;
    math::vec3 extinctionPerMetre{};
    float ior = 1.333f;
};
inline constexpr std::size_t kMaxWaterReceiverSurfaces = 2;
using WaterReceiverSurfaces = std::array<WaterReceiverSurface, kMaxWaterReceiverSurfaces>;

// Receiver lighting must never admit an interface that the scene-depth
// refraction shader will bypass.
[[nodiscard]] inline bool waterReceiverIorSupported(float ior) noexcept {
    return std::isfinite(ior) && ior > MGFX_WATER_REFRACTION_IOR_EXCLUSIVE_MIN && ior <= 3.0f;
}

// A nonabsorbing medium produces exactly unit Beer transmission for every
// path. Call only after validating that all coefficients are finite/nonnegative.
[[nodiscard]] inline bool waterReceiverHasExtinction(const WaterReceiverSurface& surface) noexcept {
    return surface.extinctionPerMetre.x > 0.f || surface.extinctionPerMetre.y > 0.f ||
           surface.extinctionPerMetre.z > 0.f;
}

namespace pbr {
// std140. Kept behind the existing planar vec4 prefix so reflection capture
// can disable receiver lighting while retaining its own plane/clipping data.
struct alignas(16) WaterReceiverParams {
    math::vec4 grid{};
    math::uvec4 extent{}; // nx,nz,indicesPerCell,enabled
    math::uvec4 counts{}; // vertexCount,indexCount,reserved,reserved
    math::vec4 extinction{}; // Beer coefficient RGB, IOR
};
struct alignas(16) WaterViewParams {
    math::vec4 planar{};
    std::array<WaterReceiverParams,kMaxWaterReceiverSurfaces> receivers{};
    // x is OpaqueDepthEncoding, set from the actual admitted descriptor.
    // Existing planar/receiver offsets remain unchanged; yz/w are reserved.
    math::vec4 opticalDepth{};
};
static_assert(sizeof(WaterReceiverParams)==64);
static_assert(offsetof(WaterViewParams, receivers)==16);
static_assert(offsetof(WaterViewParams, opticalDepth)==144);
static_assert(sizeof(WaterViewParams)==160);
} // namespace pbr
} // namespace mgfx
