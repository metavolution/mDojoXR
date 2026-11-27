// mgfx/vk/Instance.h — per-instance vertex data for instanced draws.
//
// ─── MENTAL MODEL ──────────────────────────────────────────────────────────
// The mesh pipeline always reads from TWO vertex bindings:
//
//   binding 0 — per-vertex   (mgfx::vk::Vertex — 96 B stride)
//   binding 1 — per-instance (mgfx::vk::InstanceData — 112 B stride)
//
// Non-instanced draws still go through binding 1 — they just bind a 1-entry
// identity buffer. That keeps the shader code path single and means
// `Drawable::draw` and `Drawable::drawInstanced` are the same kernel modulo
// `instanceCount` and which binding-1 buffer is bound. There is no "is this
// instanced?" branch anywhere.
//
// `pbrOverride.x` and `.y` follow the sentinel-disciplined "negative means
// inherit from the material" convention used elsewhere in mGFX:
//
//     metallic_used  = (over.x >= 0) ? over.x : material.metallic
//     roughness_used = (over.y >= 0) ? over.y : material.roughness
//
// `over.z` remains reserved for skinning palette offsets. `over.w` is the
// optional additive emissive scale: zero preserves ordinary material output;
// a positive value adds `baseColorTint.rgb * over.w` in mesh.frag. This is a
// deliberately small, bindless-free channel for procedural instance fields.
//
// We do NOT pack a material index here yet — bindless texturing comes in a
// later phase and will get its own slot. For now: one material per
// drawInstanced call, varied at the lobe level via pbrOverride.
// ───────────────────────────────────────────────────────────────────────────
#pragma once

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include <glm/glm.hpp>

#include "mgfx/math/Types.h"
#include "mgfx/scene/InstanceData.h"

namespace mgfx::vk {

// Keep the renderer spelling without a second layout or an upload conversion.
// Authored records belong to scene; only this layer defines vertex bindings.
using InstanceData = scene::InstanceData;
using scene::kIdentityInstance;

static_assert(sizeof(InstanceData) == 112,
              "Canonical instance vertex binding requires a 112-byte scene record");

struct CompactInstanceData {
    math::vec4 posRadius     = math::vec4(0.0f);
    math::vec4 baseColorTint = math::vec4(1.0f);
    math::vec4 pbrOverride   = math::vec4(-1.0f, -1.0f, 0.0f, 0.0f);
    math::vec4 velocity      = math::vec4(0.0f);
};

static_assert(sizeof(CompactInstanceData) == 64, "");
static_assert(offsetof(CompactInstanceData, posRadius)     ==  0, "");
static_assert(offsetof(CompactInstanceData, baseColorTint) == 16, "");
static_assert(offsetof(CompactInstanceData, pbrOverride)   == 32, "");
static_assert(offsetof(CompactInstanceData, velocity)      == 48, "");

inline constexpr std::uint16_t kAffine64NoMaterialSlice = 0xFFFFu;
inline constexpr std::uint32_t kAffine64OrthoUniformBit = 1u << 16u;

// 64-byte compact static affine instance stream (MNP-09, -42.9% vs 112 B InstanceData):
//   rows 0..2 of affine model matrix (48 B) + RGBA8 tint [0,1.5] RGB / [0,1] A (4 B)
//   + IEEE-754 FP16x4 pbrOverride (8 B) + materialSlice[15:0] / flags[31:16] (4 B).
struct StaticAffineInstance64 {
    math::vec4    row0{1.0f, 0.0f, 0.0f, 0.0f};
    math::vec4    row1{0.0f, 1.0f, 0.0f, 0.0f};
    math::vec4    row2{0.0f, 0.0f, 1.0f, 0.0f};
    std::uint8_t  baseColorTintRgba8[4]{170u, 170u, 170u, 255u};
    std::uint16_t pbrOverrideFp16[4]{0xBC00u, 0xBC00u, 0x0000u, 0x0000u};
    std::uint32_t materialSliceAndFlags =
        static_cast<std::uint32_t>(kAffine64NoMaterialSlice) | kAffine64OrthoUniformBit;
};

static_assert(sizeof(StaticAffineInstance64) == 64,
              "StaticAffineInstance64 must be exactly 64 bytes (1 cache line)");
static_assert(offsetof(StaticAffineInstance64, row0)                  ==  0, "");
static_assert(offsetof(StaticAffineInstance64, row1)                  == 16, "");
static_assert(offsetof(StaticAffineInstance64, row2)                  == 32, "");
static_assert(offsetof(StaticAffineInstance64, baseColorTintRgba8)    == 48, "");
static_assert(offsetof(StaticAffineInstance64, pbrOverrideFp16)       == 52, "");
static_assert(offsetof(StaticAffineInstance64, materialSliceAndFlags) == 60, "");

[[nodiscard]] inline std::uint16_t packFloat16(float value) noexcept {
    const std::uint32_t bits = std::bit_cast<std::uint32_t>(value);
    const std::uint32_t sign = (bits >> 16u) & 0x8000u;
    const std::uint32_t absBits = bits & 0x7FFFFFFFu;
    if (absBits >= 0x477FE000u) {
        if (absBits > 0x7F800000u) {
            return static_cast<std::uint16_t>(sign | 0x7E00u);
        }
        return static_cast<std::uint16_t>(sign | 0x7BFFu);
    }
    if (absBits < 0x38800000u) {
        if (absBits < 0x33000000u) {
            return static_cast<std::uint16_t>(sign);
        }
        const std::uint32_t exp = absBits >> 23u;
        const std::uint32_t mantissa = (absBits & 0x007FFFFFu) | 0x00800000u;
        const std::uint32_t shift = 126u - exp;
        const std::uint32_t halfMant = mantissa >> (shift + 13u);
        const std::uint32_t roundBit = (mantissa >> (shift + 12u)) & 1u;
        const std::uint32_t stickyMask = (1u << (shift + 12u)) - 1u;
        const std::uint32_t sticky = (mantissa & stickyMask) != 0u ? 1u : 0u;
        return static_cast<std::uint16_t>(
            sign | (halfMant + (roundBit & (sticky | (halfMant & 1u)))));
    }
    const std::uint32_t halfExpMant =
        ((absBits - 0x38000000u) >> 13u);
    const std::uint32_t roundBit = (absBits >> 12u) & 1u;
    const std::uint32_t sticky = (absBits & 0x0FFFu) != 0u ? 1u : 0u;
    const std::uint32_t rounded =
        halfExpMant + (roundBit & (sticky | (halfExpMant & 1u)));
    return static_cast<std::uint16_t>(sign | std::min<std::uint32_t>(rounded, 0x7BFFu));
}

[[nodiscard]] inline bool isPositiveUniformOrthogonalMat3(const math::mat4& m) noexcept {
    const math::vec3 c0(m[0][0], m[0][1], m[0][2]);
    const math::vec3 c1(m[1][0], m[1][1], m[1][2]);
    const math::vec3 c2(m[2][0], m[2][1], m[2][2]);
    const float l0 = glm::dot(c0, c0);
    const float l1 = glm::dot(c1, c1);
    const float l2 = glm::dot(c2, c2);
    if (!std::isfinite(l0) || !std::isfinite(l1) || !std::isfinite(l2) || l0 <= 1.0e-12f) {
        return false;
    }
    const float tol = 1.0e-4f * l0;
    if (std::abs(l1 - l0) > tol || std::abs(l2 - l0) > tol) {
        return false;
    }
    if (std::abs(glm::dot(c0, c1)) > tol ||
        std::abs(glm::dot(c0, c2)) > tol ||
        std::abs(glm::dot(c1, c2)) > tol) {
        return false;
    }
    return glm::dot(glm::cross(c0, c1), c2) > 0.0f;
}

[[nodiscard]] inline bool canPackStaticAffineInstance64(const InstanceData& src) noexcept {
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
            if (!std::isfinite(src.model[col][row])) return false;
        }
    }
    if (src.model[0][3] != 0.0f || src.model[1][3] != 0.0f ||
        src.model[2][3] != 0.0f || src.model[3][3] != 1.0f) {
        return false;
    }
    if (!std::isfinite(src.baseColorTint.x) || !std::isfinite(src.baseColorTint.y) ||
        !std::isfinite(src.baseColorTint.z) || !std::isfinite(src.baseColorTint.w) ||
        src.baseColorTint.x < -1.0e-3f || src.baseColorTint.x > 1.501f ||
        src.baseColorTint.y < -1.0e-3f || src.baseColorTint.y > 1.501f ||
        src.baseColorTint.z < -1.0e-3f || src.baseColorTint.z > 1.501f ||
        src.baseColorTint.w < -1.0e-3f || src.baseColorTint.w > 1.001f) {
        return false;
    }
    if (!std::isfinite(src.pbrOverride.x) || !std::isfinite(src.pbrOverride.y) ||
        !std::isfinite(src.pbrOverride.z) || !std::isfinite(src.pbrOverride.w) ||
        std::abs(src.pbrOverride.x) > 65000.0f ||
        std::abs(src.pbrOverride.y) > 65000.0f ||
        std::abs(src.pbrOverride.z) > 65000.0f) {
        return false;
    }
    if (src.pbrOverride.w > -10000.0f && src.pbrOverride.w <= -64.0f) {
        return false;
    }
    if (src.pbrOverride.w > 65000.0f) {
        return false;
    }
    return true;
}

[[nodiscard]] inline StaticAffineInstance64 packStaticAffineInstance64(
    const InstanceData& src,
    std::uint16_t materialSlice = kAffine64NoMaterialSlice) noexcept {
    StaticAffineInstance64 dst{};
    dst.row0 = math::vec4(src.model[0][0], src.model[1][0], src.model[2][0], src.model[3][0]);
    dst.row1 = math::vec4(src.model[0][1], src.model[1][1], src.model[2][1], src.model[3][1]);
    dst.row2 = math::vec4(src.model[0][2], src.model[1][2], src.model[2][2], src.model[3][2]);

    constexpr float kInvColorMax = 1.0f / 1.5f;
    auto quant8 = [](float v) noexcept -> std::uint8_t {
        const float c = std::clamp(v, 0.0f, 1.0f);
        return static_cast<std::uint8_t>(std::lround(c * 255.0f));
    };
    dst.baseColorTintRgba8[0] = quant8(src.baseColorTint.x * kInvColorMax);
    dst.baseColorTintRgba8[1] = quant8(src.baseColorTint.y * kInvColorMax);
    dst.baseColorTintRgba8[2] = quant8(src.baseColorTint.z * kInvColorMax);
    dst.baseColorTintRgba8[3] = quant8(src.baseColorTint.w);

    const float remappedW = (src.pbrOverride.w <= -10000.0f)
        ? (-64.0f - std::clamp(-src.pbrOverride.w - 10000.0f, 0.0f, 1024.0f))
        : std::max(src.pbrOverride.w, -63.5f);
    dst.pbrOverrideFp16[0] = packFloat16(src.pbrOverride.x);
    dst.pbrOverrideFp16[1] = packFloat16(src.pbrOverride.y);
    dst.pbrOverrideFp16[2] = packFloat16(src.pbrOverride.z);
    dst.pbrOverrideFp16[3] = packFloat16(remappedW);

    dst.materialSliceAndFlags =
        static_cast<std::uint32_t>(materialSlice) |
        (isPositiveUniformOrthogonalMat3(src.model) ? kAffine64OrthoUniformBit : 0u);
    return dst;
}

}  // namespace mgfx::vk
