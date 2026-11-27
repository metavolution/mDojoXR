#pragma once

#include <algorithm>
#include <bit>
#include <cstddef>

#include "mgfx/pbr/MaterialPack.h"
#include "mgfx/pbr/RenderSchema.h"

namespace mgfx::pbr {

// The dedicated unlit fragments do not consume render/shadow metadata. Reuse
// those four exact words for material RGBA, without enlarging the shared push
// range or quantizing HDR colors. Vertex shaders still read model/draw tint.
static_assert(offsetof(MeshPushConstantBlock, renderMode) == 80);
static_assert(offsetof(MeshPushConstantBlock, shadowCascadeIdx) == 84);
static_assert(offsetof(MeshPushConstantBlock, shadowMatrixSpace) == 88);
static_assert(offsetof(MeshPushConstantBlock, featureFlags) == 92);
static_assert(offsetof(MeshPushConstantBlock, extraData) == 96);
static_assert(sizeof(MeshPushConstantBlock) == 112);

inline void packInlineUnlitMaterial(
        MeshPushConstantBlock& push, const PackedMaterialUBO& material) noexcept {
    float strength = std::max(material.emissive.w, 0.0f);
    if ((push.featureFlags & kFeatureFlagEmissiveScale) != 0u)
        strength *= std::max(push.extraData.w, 0.0f);

    // Inline RGBA consumes the normal feature word. Emission strength is
    // nonnegative, so its otherwise unused sign (including negative zero)
    // carries visibility without quantizing color/alpha or growing the112B ABI.
    // The matching inline vertex recipe decodes it; fragments use its magnitude.
    const bool alwaysRender = (push.featureFlags & kFeatureFlagAlwaysRender) != 0u;
    push.renderMode = std::bit_cast<std::uint32_t>(material.baseColorFactor.x);
    push.shadowCascadeIdx = std::bit_cast<std::uint32_t>(material.baseColorFactor.y);
    push.shadowMatrixSpace = std::bit_cast<std::uint32_t>(material.baseColorFactor.z);
    push.featureFlags = std::bit_cast<std::uint32_t>(material.baseColorFactor.w);
    push.extraData = math::vec4(math::vec3(material.emissive), strength);
    // Authored -0 is valid nonnegative input; normalize its sign so it cannot
    // accidentally mark a Normal draw. Only visibility owns this payload bit.
    const auto strengthBits = std::bit_cast<std::uint32_t>(strength) & 0x7fffffffu;
    push.extraData.w = std::bit_cast<float>(strengthBits | (alwaysRender ? 0x80000000u : 0u));
    // Keep push.baseColor unchanged: instance emission depends on the original
    // vertex/draw/instance tint, not on material.baseColorFactor.
}

} // namespace mgfx::pbr
