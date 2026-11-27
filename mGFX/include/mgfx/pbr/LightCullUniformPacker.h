#pragma once
//
// mgfx/pbr/LightCullUniformPacker.h — Pure, NaN-safe LightCullingPass packer
//
// ============================================================================
// [EDUCATIONAL: Clustered Forward+ Frustum Slice & Push-Constant Packing]
// ----------------------------------------------------------------------------
// Architectural Role:
//   `LightCullingPass` (`shaders/light_cull.comp`) partitions each eye's view
//   frustum into a 3D logarithmic depth grid (`16 x 9 x 24 = 3,456` clusters)
//   and assigns point/spot/directional lights from `LightsBlock` to each tile.
//
//   To reconstruct each tile's view-space AABB, `light_cull.comp` unprojects
//   screen-space tile corners via `pc.invProj * clip` and computes logarithmic
//   depth slices using:
//     zSlice = log2(viewZ) * pc.scale + pc.bias
//   where:
//     scale = gridZ / log2(zFar / zNear)
//     bias  = -(gridZ * log2(zNear) / log2(zFar / zNear))
//
//   Previously, `LightCullingPass::prepareDispatch` computed `glm::inverse(proj)`
//   and logarithmic `scale`/`bias` inline without guarding against singular
//   projection matrices or degenerate `zNear`/`zFar` ratios. Extracting this
//   pure, Vulkan-device-free header ensures:
//     1. `invProj` is always finite via `safeInverseMat4OrIdentity(proj)`.
//     2. `zNear`, `zFar`, `scale`, and `bias` are finite-sanitized and guarded
//        against `zNear <= 0` or `zFar <= zNear` division-by-zero hazards.
//     3. Push-constant ABI and logarithmic slice math are unit-testable
//        without a `VkDevice`.
// ============================================================================

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "mgfx/pbr/ViewUniformPacker.h"

namespace mgfx::pbr {

inline constexpr std::uint32_t kLightCullGridX = 16u;
inline constexpr std::uint32_t kLightCullGridY = 9u;
inline constexpr std::uint32_t kLightCullGridZ = 24u;
inline constexpr std::uint32_t kLightCullMaxLights = 4096u;
inline constexpr std::uint32_t kLightCullMaxLightsPerCluster = 128u;

// Exact `shaders/light_cull.comp` push-constant layout (152 bytes).
struct LightCullPushConstants {
    math::mat4 view{1.0f};
    math::mat4 invProj{1.0f};
    std::uint32_t screenDims[2]{1u, 1u};
    float zNear = 0.1f;
    float zFar = 1000.0f;
    float scale = 1.0f;
    float bias = 0.0f;
};

static_assert(sizeof(LightCullPushConstants) == 152,
              "LightCullPushConstants must match light_cull.comp push-constant layout (152 bytes)");

struct LightCullDepthSliceParams {
    float zNear = 0.1f;
    float zFar = 1000.0f;
    float scale = 1.0f;
    float bias = 0.0f;
};

[[nodiscard]] inline LightCullDepthSliceParams computeLightCullDepthSliceParams(
    float zNear = 0.1f,
    float zFar = 1000.0f,
    std::uint32_t gridZ = kLightCullGridZ) noexcept {
    LightCullDepthSliceParams out{};
    out.zNear = std::max(1e-4f, finiteOr(zNear, 0.1f));
    const float rawFar = finiteOr(zFar, 1000.0f);
    out.zFar = (rawFar > out.zNear * 1.01f) ? rawFar : std::max(1000.0f, out.zNear * 10.0f);

    const float safeGridZ = static_cast<float>(std::max(1u, gridZ));
    const float logRatio = std::max(1e-6f, std::log2(out.zFar / out.zNear));
    out.scale = finiteOr(safeGridZ / logRatio, 1.0f);
    out.bias = finiteOr(-(safeGridZ * std::log2(out.zNear) / logRatio), 0.0f);
    return out;
}

[[nodiscard]] inline LightCullPushConstants packLightCullPushConstants(
    const math::mat4& view,
    const math::mat4& proj,
    std::uint32_t screenWidth,
    std::uint32_t screenHeight,
    float zNear = 0.1f,
    float zFar = 1000.0f,
    std::uint32_t gridZ = kLightCullGridZ) noexcept {
    LightCullPushConstants pc{};
    pc.view = safeMat4Or(view);
    pc.invProj = safeInverseMat4OrIdentity(proj);
    pc.screenDims[0] = std::max(1u, screenWidth);
    pc.screenDims[1] = std::max(1u, screenHeight);

    const LightCullDepthSliceParams slices =
        computeLightCullDepthSliceParams(zNear, zFar, gridZ);
    pc.zNear = slices.zNear;
    pc.zFar = slices.zFar;
    pc.scale = slices.scale;
    pc.bias = slices.bias;
    return pc;
}

}  // namespace mgfx::pbr
