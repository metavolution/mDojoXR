#pragma once

// Deterministic CPU block-texture encoders and reference decoders for hardware
// 4x4 16-byte compressed GPU formats (Khronos Data Format Specification v1.3):
//   - ASTC 4x4 LDR (`Astc4x4Srgb` / `Astc4x4Unorm`, Khronos DFS §23):
//       * Void-extent UNORM16 constant blocks (`0xFFFFFFFFFFFFFDFC`)
//       * Single-plane CEM=8 (LDR RGB Direct, 8-bit endpoints + 4x4 3-bit weights)
//       * Single-plane CEM=12 (LDR RGBA Direct, 8-bit endpoints + 4x4 2-bit weights)
//   - EAC_R11G11_UNORM (`EacR11G11Unorm`, Khronos DFS §16.4):
//       * Dual 11-bit [0..2047] tangent-normal (X, Y) blocks with Z reconstructed
//         in shader (`z = sqrt(max(0, 1 - x^2 - y^2))`).
//   - BC5_UNORM (`Bc5Unorm`, Khronos DFS §14.5):
//       * Dual 8-bit endpoint + 3-bit interpolated tangent-normal (X, Y) blocks.
//   - BC7 (`Bc7Srgb` / `Bc7Unorm`, Khronos DFS §14.7 Mode 6):
//       * Single-subset 7-bit RGBA + 1 P-bit (= full 8-bit RGBA endpoints) + 4-bit weights.

#include <array>
#include <cstddef>
#include <cstdint>

#include "mgfx/math/Types.h"

namespace mgfx::core {
class TaskGraph;
}

namespace mgfx::scene {

[[nodiscard]] constexpr std::size_t blockCount4x4(
    std::uint32_t width, std::uint32_t height) noexcept {
    const std::size_t bx = (static_cast<std::size_t>(width) + 3u) / 4u;
    const std::size_t by = (static_cast<std::size_t>(height) + 3u) / 4u;
    return bx * by;
}

[[nodiscard]] constexpr std::size_t mipBytes4x4Block16(
    std::uint32_t width, std::uint32_t height) noexcept {
    return blockCount4x4(width, height) * 16u;
}

// Encode a tightly packed RGBA8 mip image (`width * height * 4` bytes) into
// single-plane ASTC 4x4 RGB blocks (`A = 255` guaranteed on all texels).
void encodeAstc4x4RgbMip(
    const std::uint8_t* rgba8Src,
    std::uint32_t width,
    std::uint32_t height,
    std::uint8_t* dstBlocks,
    core::TaskGraph* optionalTaskGraph = nullptr) noexcept;

// Encode a tightly packed RGBA8 mip image (`width * height * 4` bytes) into
// single-plane ASTC 4x4 RGBA blocks (uses CEM=8 when alpha is uniformly 255,
// void-extent when constant, and CEM=12 otherwise).
void encodeAstc4x4RgbaMip(
    const std::uint8_t* rgba8Src,
    std::uint32_t width,
    std::uint32_t height,
    std::uint8_t* dstBlocks,
    core::TaskGraph* optionalTaskGraph = nullptr) noexcept;

// Encode tangent-space normals directly from unnormalized/normalized float
// vectors (`width * height` elements) into 11-bit EAC_R11G11_UNORM blocks.
void encodeEacR11G11NormalMip(
    const math::vec3* accumNormals,
    std::uint32_t width,
    std::uint32_t height,
    std::uint8_t* dstBlocks,
    core::TaskGraph* optionalTaskGraph = nullptr) noexcept;

// Encode tangent-space normals directly from float vectors into BC5_UNORM blocks.
void encodeBc5NormalMip(
    const math::vec3* accumNormals,
    std::uint32_t width,
    std::uint32_t height,
    std::uint8_t* dstBlocks,
    core::TaskGraph* optionalTaskGraph = nullptr) noexcept;

// Encode a tightly packed RGBA8 mip image into BC7 Mode 6 16-byte blocks.
void encodeBc7RgbaMip(
    const std::uint8_t* rgba8Src,
    std::uint32_t width,
    std::uint32_t height,
    std::uint8_t* dstBlocks,
    core::TaskGraph* optionalTaskGraph = nullptr) noexcept;

// Reference Khronos decoders for 4x4 blocks (row-major 16 texels) used by
// deterministic codec contract tests.
void decodeAstc4x4BlockUnorm8(
    const std::uint8_t block[16],
    bool srgb,
    std::uint8_t outRgba8[16 * 4]) noexcept;

void decodeEacR11G11BlockFloat(
    const std::uint8_t block[16],
    std::array<float, 2> outRg[16]) noexcept;

void decodeBc5BlockUnorm8(
    const std::uint8_t block[16],
    std::array<std::uint8_t, 2> outRg[16]) noexcept;

void decodeBc7Mode6BlockUnorm8(
    const std::uint8_t block[16],
    std::uint8_t outRgba8[16 * 4]) noexcept;

} // namespace mgfx::scene
