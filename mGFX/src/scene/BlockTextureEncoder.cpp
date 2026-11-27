#include "mgfx/scene/BlockTextureEncoder.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <future>
#include <limits>
#include <vector>

#include "mgfx/core/TaskGraph.h"

namespace mgfx::scene {
namespace {

constexpr std::int32_t kEacModifierTable[16][8] = {
    {-3, -6, -9, -15, 2, 5, 8, 14},
    {-3, -7, -10, -13, 2, 6, 9, 12},
    {-2, -5, -8, -13, 1, 4, 7, 12},
    {-2, -4, -6, -13, 1, 3, 5, 12},
    {-3, -6, -8, -12, 2, 5, 7, 11},
    {-3, -7, -9, -11, 2, 6, 8, 10},
    {-4, -7, -8, -11, 3, 6, 7, 10},
    {-3, -5, -8, -11, 2, 4, 7, 10},
    {-2, -6, -8, -10, 1, 5, 7, 9},
    {-2, -5, -8, -10, 1, 4, 7, 9},
    {-2, -4, -8, -10, 1, 3, 7, 9},
    {-2, -5, -7, -10, 1, 4, 6, 9},
    {-3, -4, -7, -10, 2, 3, 6, 9},
    {-1, -2, -3, -10, 0, 1, 2, 9},
    {-4, -6, -8, -9, 3, 5, 7, 8},
    {-3, -5, -7, -9, 2, 4, 6, 8},
};

// ASTC §23.14 unquantized weight tables in [0..64]:
constexpr std::int32_t kAstcUqWeight3Bit[8] = {0, 9, 18, 27, 37, 46, 55, 64};
constexpr std::int32_t kAstcUqWeight2Bit[4] = {0, 21, 43, 64};

// BC7 4-bit interpolation weights in [0..64] (Khronos DFS §14.7 Table 84):
constexpr std::int32_t kBc7Weight4Bit[16] = {
    0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};

struct Block128 {
    std::uint64_t lo = 0;
    std::uint64_t hi = 0;

    void setBit(std::uint32_t bit, std::uint64_t val) noexcept {
        if ((val & 1u) == 0u) return;
        if (bit < 64u) {
            lo |= (std::uint64_t{1} << bit);
        } else {
            hi |= (std::uint64_t{1} << (bit - 64u));
        }
    }

    void setBits(std::uint32_t bitOffset, std::uint32_t bitCount, std::uint64_t value) noexcept {
        for (std::uint32_t i = 0; i < bitCount; ++i) {
            setBit(bitOffset + i, (value >> i) & 1u);
        }
    }

    [[nodiscard]] std::uint32_t getBit(std::uint32_t bit) const noexcept {
        if (bit < 64u) {
            return static_cast<std::uint32_t>((lo >> bit) & 1u);
        }
        return static_cast<std::uint32_t>((hi >> (bit - 64u)) & 1u);
    }

    [[nodiscard]] std::uint64_t getBits(std::uint32_t bitOffset, std::uint32_t bitCount) const noexcept {
        std::uint64_t out = 0;
        for (std::uint32_t i = 0; i < bitCount; ++i) {
            out |= (static_cast<std::uint64_t>(getBit(bitOffset + i)) << i);
        }
        return out;
    }

    void writeBytes(std::uint8_t dst[16]) const noexcept {
        if constexpr (std::endian::native == std::endian::little) {
            std::memcpy(dst, &lo, 8u);
            std::memcpy(dst + 8u, &hi, 8u);
        } else {
            for (std::uint32_t i = 0; i < 8u; ++i) {
                dst[i] = static_cast<std::uint8_t>((lo >> (8u * i)) & 0xFFu);
                dst[8u + i] = static_cast<std::uint8_t>((hi >> (8u * i)) & 0xFFu);
            }
        }
    }

    static Block128 fromBytes(const std::uint8_t src[16]) noexcept {
        Block128 b{};
        if constexpr (std::endian::native == std::endian::little) {
            std::memcpy(&b.lo, src, 8u);
            std::memcpy(&b.hi, src + 8u, 8u);
        } else {
            for (std::uint32_t i = 0; i < 8u; ++i) {
                b.lo |= (static_cast<std::uint64_t>(src[i]) << (8u * i));
                b.hi |= (static_cast<std::uint64_t>(src[8u + i]) << (8u * i));
            }
        }
        return b;
    }
};

inline void writeBigEndian64(std::uint64_t word, std::uint8_t dst[8]) noexcept {
    if constexpr (std::endian::native == std::endian::little) {
        const std::uint64_t be = std::byteswap(word);
        std::memcpy(dst, &be, 8u);
    } else if constexpr (std::endian::native == std::endian::big) {
        std::memcpy(dst, &word, 8u);
    } else {
        for (std::uint32_t i = 0; i < 8u; ++i) {
            dst[i] = static_cast<std::uint8_t>((word >> (56u - 8u * i)) & 0xFFu);
        }
    }
}

inline std::uint64_t readBigEndian64(const std::uint8_t src[8]) noexcept {
    if constexpr (std::endian::native == std::endian::little) {
        std::uint64_t be = 0;
        std::memcpy(&be, src, 8u);
        return std::byteswap(be);
    } else if constexpr (std::endian::native == std::endian::big) {
        std::uint64_t be = 0;
        std::memcpy(&be, src, 8u);
        return be;
    } else {
        std::uint64_t word = 0;
        for (std::uint32_t i = 0; i < 8u; ++i) {
            word = (word << 8u) | static_cast<std::uint64_t>(src[i]);
        }
        return word;
    }
}

inline void gatherRgba8Block4x4(
    const std::uint8_t* src,
    std::uint32_t width,
    std::uint32_t height,
    std::uint32_t bx,
    std::uint32_t by,
    std::uint8_t outTexels[16 * 4],
    bool forceOpaqueAlpha) noexcept {
    for (std::uint32_t ly = 0; ly < 4u; ++ly) {
        const std::uint32_t sy = std::min(by * 4u + ly, height - 1u);
        for (std::uint32_t lx = 0; lx < 4u; ++lx) {
            const std::uint32_t sx = std::min(bx * 4u + lx, width - 1u);
            const std::size_t srcIdx = (static_cast<std::size_t>(sy) * width + sx) * 4u;
            const std::uint32_t dstIdx = (ly * 4u + lx) * 4u;
            outTexels[dstIdx + 0u] = src[srcIdx + 0u];
            outTexels[dstIdx + 1u] = src[srcIdx + 1u];
            outTexels[dstIdx + 2u] = src[srcIdx + 2u];
            outTexels[dstIdx + 3u] = forceOpaqueAlpha ? 255u : src[srcIdx + 3u];
        }
    }
}

inline void gatherNormalBlock4x4(
    const math::vec3* accumNormals,
    std::uint32_t width,
    std::uint32_t height,
    std::uint32_t bx,
    std::uint32_t by,
    float outNx[16],
    float outNy[16]) noexcept {
    for (std::uint32_t ly = 0; ly < 4u; ++ly) {
        const std::uint32_t sy = std::min(by * 4u + ly, height - 1u);
        for (std::uint32_t lx = 0; lx < 4u; ++lx) {
            const std::uint32_t sx = std::min(bx * 4u + lx, width - 1u);
            const math::vec3 raw = accumNormals[static_cast<std::size_t>(sy) * width + sx];
            const float len2 = raw.x * raw.x + raw.y * raw.y + raw.z * raw.z;
            float ux = 0.5f;
            float uy = 0.5f;
            if (len2 > 1.0e-10f) {
                const float invLen = 1.0f / std::sqrt(len2);
                ux = std::clamp((raw.x * invLen) * 0.5f + 0.5f, 0.0f, 1.0f);
                uy = std::clamp((raw.y * invLen) * 0.5f + 0.5f, 0.0f, 1.0f);
            }
            const std::uint32_t idx = ly * 4u + lx;
            outNx[idx] = ux;
            outNy[idx] = uy;
        }
    }
}

// Compute principal-axis endpoints (e0, e1) in [0..255] across `numChannels` (3 or 4).
inline void fitPrincipalAxisEndpoints(
    const std::uint8_t texels[16 * 4],
    std::uint32_t numChannels,
    std::uint8_t e0[4],
    std::uint8_t e1[4]) noexcept {
    float mean[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    std::uint8_t cMin[4] = {255u, 255u, 255u, 255u};
    std::uint8_t cMax[4] = {0u, 0u, 0u, 0u};
    for (std::uint32_t i = 0; i < 16u; ++i) {
        for (std::uint32_t c = 0; c < numChannels; ++c) {
            const std::uint8_t v = texels[i * 4u + c];
            mean[c] += static_cast<float>(v);
            cMin[c] = std::min(cMin[c], v);
            cMax[c] = std::max(cMax[c], v);
        }
    }
    for (std::uint32_t c = 0; c < numChannels; ++c) {
        mean[c] *= (1.0f / 16.0f);
    }

    // 4 power iterations on the 3D/4D covariance matrix starting from (cMax - cMin):
    float axis[4] = {
        static_cast<float>(cMax[0]) - static_cast<float>(cMin[0]),
        static_cast<float>(cMax[1]) - static_cast<float>(cMin[1]),
        static_cast<float>(cMax[2]) - static_cast<float>(cMin[2]),
        numChannels == 4u ? (static_cast<float>(cMax[3]) - static_cast<float>(cMin[3])) : 0.0f,
    };
    float axisLen2 = 0.0f;
    for (std::uint32_t c = 0; c < numChannels; ++c) axisLen2 += axis[c] * axis[c];
    if (axisLen2 < 1.0e-6f) {
        for (std::uint32_t c = 0; c < numChannels; ++c) {
            e0[c] = cMin[c];
            e1[c] = cMax[c];
        }
        if (numChannels == 3u) {
            e0[3] = 255u;
            e1[3] = 255u;
        }
        return;
    }

    for (int iter = 0; iter < 4; ++iter) {
        float nextAxis[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        for (std::uint32_t i = 0; i < 16u; ++i) {
            float dot = 0.0f;
            float diff[4];
            for (std::uint32_t c = 0; c < numChannels; ++c) {
                diff[c] = static_cast<float>(texels[i * 4u + c]) - mean[c];
                dot += diff[c] * axis[c];
            }
            for (std::uint32_t c = 0; c < numChannels; ++c) {
                nextAxis[c] += dot * diff[c];
            }
        }
        float len2 = 0.0f;
        for (std::uint32_t c = 0; c < numChannels; ++c) len2 += nextAxis[c] * nextAxis[c];
        if (len2 < 1.0e-8f) break;
        const float invLen = 1.0f / std::sqrt(len2);
        for (std::uint32_t c = 0; c < numChannels; ++c) axis[c] = nextAxis[c] * invLen;
    }

    float minProj = 1.0e30f;
    float maxProj = -1.0e30f;
    for (std::uint32_t i = 0; i < 16u; ++i) {
        float p = 0.0f;
        for (std::uint32_t c = 0; c < numChannels; ++c) {
            p += (static_cast<float>(texels[i * 4u + c]) - mean[c]) * axis[c];
        }
        minProj = std::min(minProj, p);
        maxProj = std::max(maxProj, p);
    }

    for (std::uint32_t c = 0; c < numChannels; ++c) {
        const float p0 = std::clamp(mean[c] + minProj * axis[c], 0.0f, 255.0f);
        const float p1 = std::clamp(mean[c] + maxProj * axis[c], 0.0f, 255.0f);
        e0[c] = static_cast<std::uint8_t>(std::lround(p0));
        e1[c] = static_cast<std::uint8_t>(std::lround(p1));
    }
    if (numChannels == 3u) {
        e0[3] = 255u;
        e1[3] = 255u;
    }
}

inline void encodeAstcVoidExtentBlock(
    const std::uint8_t rgba[4],
    std::uint8_t dstBlock[16]) noexcept {
    // Khronos DFS §23.13: LDR constant-color void-extent block.
    // Bits 11..0 = 0xDFC (LDR void-extent), bits 63..12 = all 1s (constant-color).
    Block128 blk{};
    blk.lo = 0xFFFFFFFFFFFFFDFCull;
    const std::uint64_t r16 = static_cast<std::uint64_t>(rgba[0]) * 257ull;
    const std::uint64_t g16 = static_cast<std::uint64_t>(rgba[1]) * 257ull;
    const std::uint64_t b16 = static_cast<std::uint64_t>(rgba[2]) * 257ull;
    const std::uint64_t a16 = static_cast<std::uint64_t>(rgba[3]) * 257ull;
    blk.hi = r16 | (g16 << 16u) | (b16 << 32u) | (a16 << 48u);
    blk.writeBytes(dstBlock);
}

inline void encodeAstcSinglePlaneBlock(
    const std::uint8_t texels[16 * 4],
    bool hasNonOpaqueAlpha,
    std::uint8_t dstBlock[16]) noexcept {
    // Check constant-color shortcut first (exact UNORM16 void-extent):
    bool isConstant = true;
    for (std::uint32_t i = 1; i < 16u; ++i) {
        if (texels[i * 4u + 0u] != texels[0] ||
            texels[i * 4u + 1u] != texels[1] ||
            texels[i * 4u + 2u] != texels[2] ||
            texels[i * 4u + 3u] != texels[3]) {
            isConstant = false;
            break;
        }
    }
    if (isConstant) {
        encodeAstcVoidExtentBlock(texels, dstBlock);
        return;
    }

    const std::uint32_t numChannels = hasNonOpaqueAlpha ? 4u : 3u;
    std::uint8_t e0[4]{};
    std::uint8_t e1[4]{};
    fitPrincipalAxisEndpoints(texels, numChannels, e0, e1);

    // Enforce Khronos DFS §23.12.2 direct-mode ordering (`s0 <= s1`) so the
    // hardware decoder uses direct RGB/RGBA without blue-contraction:
    const std::uint32_t s0 =
        static_cast<std::uint32_t>(e0[0]) + e0[1] + e0[2];
    const std::uint32_t s1 =
        static_cast<std::uint32_t>(e1[0]) + e1[1] + e1[2];
    if (s0 > s1) {
        for (std::uint32_t c = 0; c < 4u; ++c) {
            std::swap(e0[c], e1[c]);
        }
    }

    Block128 blk{};
    if (!hasNonOpaqueAlpha) {
        // Mode A: 4x4 weight grid (`B=0 -> N=4`, `A=2 -> M=4`), `D=0`, `H=0`, `R=7` (3-bit weights [0..7]),
        // `part_count = 1` (`bits 12..11 = 00`), `CEM = 8` (`LDR RGB Direct`, bits 16..13 = 0b1000).
        // `block_mode = 0b0_0_00_10_1_00_11 = 0x053`.
        // 6 endpoint bytes `(R0, R1, G0, G1, B0, B1)` starting at bit 17 (48 bits -> bits 17..64).
        const std::uint64_t ep48 =
            static_cast<std::uint64_t>(e0[0]) |
            (static_cast<std::uint64_t>(e1[0]) << 8u) |
            (static_cast<std::uint64_t>(e0[1]) << 16u) |
            (static_cast<std::uint64_t>(e1[1]) << 24u) |
            (static_cast<std::uint64_t>(e0[2]) << 32u) |
            (static_cast<std::uint64_t>(e1[2]) << 40u);
        blk.lo = 0x10053ull | (ep48 << 17u);
        blk.hi = (ep48 >> 47u);

        std::int32_t interpLut[3][8];
        for (std::uint32_t c = 0; c < 3u; ++c) {
            const std::int32_t c0 = static_cast<std::int32_t>(e0[c]) * 257;
            const std::int32_t c1 = static_cast<std::int32_t>(e1[c]) * 257;
            for (std::uint32_t w = 0; w < 8u; ++w) {
                const std::int32_t uq = kAstcUqWeight3Bit[w];
                interpLut[c][w] = ((c0 * (64 - uq) + c1 * uq + 32) >> 6) >> 8;
            }
        }

        // 16 x 3-bit weights (48 bits) packed bit-reversed from bit 127 downwards:
        constexpr std::uint32_t kBitRev3[8] = {0u, 4u, 2u, 6u, 1u, 5u, 3u, 7u};
        for (std::uint32_t i = 0; i < 16u; ++i) {
            const std::int32_t tr = static_cast<std::int32_t>(texels[i * 4u + 0u]);
            const std::int32_t tg = static_cast<std::int32_t>(texels[i * 4u + 1u]);
            const std::int32_t tb = static_cast<std::int32_t>(texels[i * 4u + 2u]);
            std::uint32_t bestW = 0u;
            std::int32_t bestErr = std::numeric_limits<std::int32_t>::max();
            for (std::uint32_t w = 0; w < 8u; ++w) {
                const std::int32_t dr = interpLut[0][w] - tr;
                const std::int32_t dg = interpLut[1][w] - tg;
                const std::int32_t db = interpLut[2][w] - tb;
                const std::int32_t err = dr * dr + dg * dg + db * db;
                if (err < bestErr) {
                    bestErr = err;
                    bestW = w;
                }
            }
            blk.hi |= static_cast<std::uint64_t>(kBitRev3[bestW]) << (61u - 3u * i);
        }
    } else {
        // Mode B: 4x4 weight grid (`B=0 -> N=4`, `A=2 -> M=4`), `D=0`, `H=0`, `R=4` (2-bit weights [0..3]),
        // `part_count = 1` (`bits 12..11 = 00`), `CEM = 12` (`LDR RGBA Direct`, bits 16..13 = 0b1100).
        // `R = 4 = 0b100 -> R2=1 (bit 1), R1=0 (bit 0), R0=0 (bit 4)`:
        // `block_mode = 0b0_0_00_10_0_00_10 = 0x042`.
        // 8 endpoint bytes `(R0, R1, G0, G1, B0, B1, A0, A1)` starting at bit 17 (64 bits -> bits 17..80).
        const std::uint64_t ep64 =
            static_cast<std::uint64_t>(e0[0]) |
            (static_cast<std::uint64_t>(e1[0]) << 8u) |
            (static_cast<std::uint64_t>(e0[1]) << 16u) |
            (static_cast<std::uint64_t>(e1[1]) << 24u) |
            (static_cast<std::uint64_t>(e0[2]) << 32u) |
            (static_cast<std::uint64_t>(e1[2]) << 40u) |
            (static_cast<std::uint64_t>(e0[3]) << 48u) |
            (static_cast<std::uint64_t>(e1[3]) << 56u);
        blk.lo = 0x18042ull | (ep64 << 17u);
        blk.hi = (ep64 >> 47u);

        std::int32_t interpLut[4][4];
        for (std::uint32_t c = 0; c < 4u; ++c) {
            const std::int32_t c0 = static_cast<std::int32_t>(e0[c]) * 257;
            const std::int32_t c1 = static_cast<std::int32_t>(e1[c]) * 257;
            for (std::uint32_t w = 0; w < 4u; ++w) {
                const std::int32_t uq = kAstcUqWeight2Bit[w];
                interpLut[c][w] = ((c0 * (64 - uq) + c1 * uq + 32) >> 6) >> 8;
            }
        }

        // 16 x 2-bit weights (32 bits -> bits 127..96) packed bit-reversed from bit 127 downwards:
        constexpr std::uint32_t kBitRev2[4] = {0u, 2u, 1u, 3u};
        for (std::uint32_t i = 0; i < 16u; ++i) {
            const std::int32_t tr = static_cast<std::int32_t>(texels[i * 4u + 0u]);
            const std::int32_t tg = static_cast<std::int32_t>(texels[i * 4u + 1u]);
            const std::int32_t tb = static_cast<std::int32_t>(texels[i * 4u + 2u]);
            const std::int32_t ta = static_cast<std::int32_t>(texels[i * 4u + 3u]);
            std::uint32_t bestW = 0u;
            std::int32_t bestErr = std::numeric_limits<std::int32_t>::max();
            for (std::uint32_t w = 0; w < 4u; ++w) {
                const std::int32_t dr = interpLut[0][w] - tr;
                const std::int32_t dg = interpLut[1][w] - tg;
                const std::int32_t db = interpLut[2][w] - tb;
                const std::int32_t da = interpLut[3][w] - ta;
                const std::int32_t err = dr * dr + dg * dg + db * db + da * da;
                if (err < bestErr) {
                    bestErr = err;
                    bestW = w;
                }
            }
            blk.hi |= static_cast<std::uint64_t>(kBitRev2[bestW]) << (62u - 2u * i);
        }
    }

    blk.writeBytes(dstBlock);
}

// Encode a single 4x4 channel of normalized [0, 1] values into a 64-bit EAC_R11_UNORM block
// (Khronos DFS §16.4; note column-major pixel order k = x * 4 + y!).
inline void encodeEacR11ChannelBlock(
    const float srcRowMajor[16],
    std::uint8_t dstBytes[8]) noexcept {
    std::int32_t target11[16];
    std::int32_t vMin = 2047;
    std::int32_t vMax = 0;
    std::int32_t vSum = 0;
    for (std::uint32_t x = 0; x < 4u; ++x) {
        for (std::uint32_t y = 0; y < 4u; ++y) {
            const std::uint32_t colMajorIdx = x * 4u + y;
            const std::int32_t q = std::clamp(
                static_cast<std::int32_t>(std::lround(srcRowMajor[y * 4u + x] * 2047.0f)),
                0, 2047);
            target11[colMajorIdx] = q;
            vMin = std::min(vMin, q);
            vMax = std::max(vMax, q);
            vSum += q;
        }
    }

    const std::int32_t span = vMax - vMin;
    const std::int32_t avgBase = std::clamp((vSum / 16 - 4 + 4) / 8, 0, 255);

    std::uint64_t bestWord = 0;
    std::int64_t bestErr = std::numeric_limits<std::int64_t>::max();

    // Candidate (multiplier) search:
    //   - When span <= 29, multiplier = 0 gives exact 1/2047 11-bit step!
    //   - Otherwise test tightly bracketed multipliers around span / (20 * 8).
    std::uint32_t multCandidates[3] = {0u, 1u, 2u};
    std::uint32_t multCount = 0u;
    if (span <= 29) {
        multCandidates[multCount++] = 0u;
        multCandidates[multCount++] = 1u;
    } else {
        const std::uint32_t estMult = static_cast<std::uint32_t>(
            std::clamp((span + 80) / 160, 1, 15));
        if (estMult > 1u) multCandidates[multCount++] = estMult - 1u;
        multCandidates[multCount++] = estMult;
        if (estMult < 15u) multCandidates[multCount++] = estMult + 1u;
    }

    // Flat 4x4 channel block fast-path (preserves exact candidate/table tie-breaking):
    if (vMin == vMax) {
        const std::int32_t t = vMin;
        const std::int32_t base = std::clamp((t - 4 + 4) / 8, 0, 255);
        const std::int32_t center = base * 8 + 4;
        for (std::uint32_t mult = 0u; mult <= 1u; ++mult) {
            const std::int32_t step = (mult == 0u) ? 1 : 8;
            for (std::uint32_t tableIdx = 0u; tableIdx < 16u; ++tableIdx) {
                const std::int32_t* modRow = kEacModifierTable[tableIdx];
                std::uint32_t bestP = 0u;
                std::int32_t bestDiff = std::abs(t - std::clamp(center + modRow[0] * step, 0, 2047));
                for (std::uint32_t p = 1u; p < 8u; ++p) {
                    const std::int32_t r = std::clamp(center + modRow[p] * step, 0, 2047);
                    const std::int32_t d = std::abs(t - r);
                    if (d < bestDiff) {
                        bestDiff = d;
                        bestP = p;
                    }
                }
                const std::int64_t err = 16LL * static_cast<std::int64_t>(bestDiff) * bestDiff;
                if (err < bestErr) {
                    bestErr = err;
                    bestWord = (static_cast<std::uint64_t>(base) << 56u) |
                               (static_cast<std::uint64_t>(mult) << 52u) |
                               (static_cast<std::uint64_t>(tableIdx) << 48u) |
                               (static_cast<std::uint64_t>(bestP) * 0x249249249249ull);
                    if (err == 0) {
                        writeBigEndian64(bestWord, dstBytes);
                        return;
                    }
                }
            }
        }
        writeBigEndian64(bestWord, dstBytes);
        return;
    }

    for (std::uint32_t mi = 0; mi < multCount; ++mi) {
        const std::uint32_t mult = multCandidates[mi];
        const std::int32_t step = (mult == 0u) ? 1 : static_cast<std::int32_t>(mult * 8u);

        // Test 2 base_codewords around the midpoint / mean:
        const std::int32_t midBase = std::clamp(((vMin + vMax) / 2 - 4 + 4) / 8, 0, 255);
        const std::int32_t bases[2] = {midBase, avgBase};
        const std::uint32_t baseCount = (bases[0] == bases[1]) ? 1u : 2u;

        for (std::uint32_t bi = 0; bi < baseCount; ++bi) {
            const std::int32_t base = bases[bi];
            const std::int32_t center = base * 8 + 4;

            for (std::uint32_t tableIdx = 0; tableIdx < 16u; ++tableIdx) {
                const std::int32_t* modRow = kEacModifierTable[tableIdx];
                // Branch-and-bound lower bound: row[3] is always min modifier and
                // row[7] is always max modifier; clamp preserves ordering.
                const std::int32_t loVal = std::clamp(center + modRow[3] * step, 0, 2047);
                const std::int32_t hiVal = std::clamp(center + modRow[7] * step, 0, 2047);
                std::int64_t minErrBound = 0;
                if (vMin < loVal) {
                    const std::int64_t d = static_cast<std::int64_t>(loVal - vMin);
                    minErrBound += d * d;
                }
                if (vMax > hiVal) {
                    const std::int64_t d = static_cast<std::int64_t>(vMax - hiVal);
                    minErrBound += d * d;
                }
                if (minErrBound >= bestErr) continue;

                std::int32_t reconLut[8];
                for (std::uint32_t p = 0; p < 8u; ++p) {
                    reconLut[p] = std::clamp(center + modRow[p] * step, 0, 2047);
                }

                std::int64_t err = 0;
                std::uint64_t indicesBits = 0;
                for (std::uint32_t k = 0; k < 16u; ++k) {
                    const std::int32_t t = target11[k];
                    std::uint32_t bestP = 0u;
                    std::int32_t bestDiff = std::abs(t - reconLut[0]);
                    for (std::uint32_t p = 1; p < 8u; ++p) {
                        const std::int32_t d = std::abs(t - reconLut[p]);
                        if (d < bestDiff) {
                            bestDiff = d;
                            bestP = p;
                        }
                    }
                    err += static_cast<std::int64_t>(bestDiff) * bestDiff;
                    if (err >= bestErr) break;
                    indicesBits |= (static_cast<std::uint64_t>(bestP) << (45u - 3u * k));
                }

                if (err < bestErr) {
                    bestErr = err;
                    bestWord = (static_cast<std::uint64_t>(base) << 56u) |
                               (static_cast<std::uint64_t>(mult) << 52u) |
                               (static_cast<std::uint64_t>(tableIdx) << 48u) |
                               indicesBits;
                    if (err == 0) {
                        writeBigEndian64(bestWord, dstBytes);
                        return;
                    }
                }
            }
        }
    }

    writeBigEndian64(bestWord, dstBytes);
}

inline void encodeBc4ChannelBlock(
    const float srcRowMajor[16],
    std::uint8_t dstBytes[8]) noexcept {
    std::uint8_t q[16];
    std::uint8_t vMin = 255u;
    std::uint8_t vMax = 0u;
    for (std::uint32_t i = 0; i < 16u; ++i) {
        const auto v = static_cast<std::uint8_t>(
            std::clamp(std::lround(srcRowMajor[i] * 255.0f), 0l, 255l));
        q[i] = v;
        vMin = std::min(vMin, v);
        vMax = std::max(vMax, v);
    }

    const std::uint8_t e0 = vMax;
    const std::uint8_t e1 = vMin;
    std::int32_t palette[8];
    palette[0] = e0;
    palette[1] = e1;
    if (e0 > e1) {
        for (std::uint32_t j = 1; j <= 6u; ++j) {
            palette[j + 1u] = static_cast<std::int32_t>(
                ((7u - j) * static_cast<std::uint32_t>(e0) + j * static_cast<std::uint32_t>(e1) + 3u) / 7u);
        }
    } else {
        for (std::uint32_t j = 2; j < 8u; ++j) palette[j] = e0;
    }

    std::uint64_t word = static_cast<std::uint64_t>(e0) |
                         (static_cast<std::uint64_t>(e1) << 8u);
    if (e0 > e1) {
        for (std::uint32_t i = 0; i < 16u; ++i) {
            std::uint32_t bestIdx = 0u;
            std::int32_t bestDiff = std::abs(static_cast<std::int32_t>(q[i]) - palette[0]);
            for (std::uint32_t p = 1; p < 8u; ++p) {
                const std::int32_t d = std::abs(static_cast<std::int32_t>(q[i]) - palette[p]);
                if (d < bestDiff) {
                    bestDiff = d;
                    bestIdx = p;
                }
            }
            word |= (static_cast<std::uint64_t>(bestIdx) << (16u + 3u * i));
        }
    }
    for (std::uint32_t i = 0; i < 8u; ++i) {
        dstBytes[i] = static_cast<std::uint8_t>((word >> (8u * i)) & 0xFFu);
    }
}

inline void encodeBc7Mode6SingleBlock(
    const std::uint8_t texels[16 * 4],
    std::uint8_t dstBlock[16]) noexcept {
    std::uint8_t e0[4]{};
    std::uint8_t e1[4]{};
    fitPrincipalAxisEndpoints(texels, 4u, e0, e1);

    // Choose shared P-bits p0, p1 from the majority LSB across RGBA:
    auto choosePbit = [](const std::uint8_t ep[4]) noexcept -> std::uint8_t {
        std::uint32_t ones = (ep[0] & 1u) + (ep[1] & 1u) + (ep[2] & 1u) + (ep[3] & 1u);
        return ones >= 2u ? 1u : 0u;
    };
    std::uint8_t p0 = choosePbit(e0);
    std::uint8_t p1 = choosePbit(e1);
    std::uint8_t q0[4];
    std::uint8_t q1[4];
    for (std::uint32_t c = 0; c < 4u; ++c) {
        q0[c] = static_cast<std::uint8_t>((e0[c] & 0xFEu) | p0);
        q1[c] = static_cast<std::uint8_t>((e1[c] & 0xFEu) | p1);
    }

    std::int32_t interpLut[4][16];
    for (std::uint32_t c = 0; c < 4u; ++c) {
        const std::int32_t c0 = static_cast<std::int32_t>(q0[c]);
        const std::int32_t c1 = static_cast<std::int32_t>(q1[c]);
        for (std::uint32_t w = 0; w < 16u; ++w) {
            const std::int32_t uq = kBc7Weight4Bit[w];
            interpLut[c][w] = ((64 - uq) * c0 + uq * c1 + 32) >> 6;
        }
    }

    std::uint32_t weights[16]{};
    for (std::uint32_t i = 0; i < 16u; ++i) {
        const std::int32_t tr = static_cast<std::int32_t>(texels[i * 4u + 0u]);
        const std::int32_t tg = static_cast<std::int32_t>(texels[i * 4u + 1u]);
        const std::int32_t tb = static_cast<std::int32_t>(texels[i * 4u + 2u]);
        const std::int32_t ta = static_cast<std::int32_t>(texels[i * 4u + 3u]);
        std::uint32_t bestW = 0u;
        std::int32_t bestErr = std::numeric_limits<std::int32_t>::max();
        for (std::uint32_t w = 0; w < 16u; ++w) {
            const std::int32_t dr = interpLut[0][w] - tr;
            const std::int32_t dg = interpLut[1][w] - tg;
            const std::int32_t db = interpLut[2][w] - tb;
            const std::int32_t da = interpLut[3][w] - ta;
            const std::int32_t err = dr * dr + dg * dg + db * db + da * da;
            if (err < bestErr) {
                bestErr = err;
                bestW = w;
            }
        }
        weights[i] = bestW;
    }

    // BC7 Mode 6 anchor texel 0 requires MSB == 0 (`weights[0] <= 7`):
    if (weights[0] >= 8u) {
        for (std::uint32_t c = 0; c < 4u; ++c) std::swap(q0[c], q1[c]);
        std::swap(p0, p1);
        for (std::uint32_t i = 0; i < 16u; ++i) weights[i] = 15u - weights[i];
    }

    Block128 blk{};
    const std::uint64_t ep56 =
        static_cast<std::uint64_t>(q0[0] >> 1u) |
        (static_cast<std::uint64_t>(q1[0] >> 1u) << 7u) |
        (static_cast<std::uint64_t>(q0[1] >> 1u) << 14u) |
        (static_cast<std::uint64_t>(q1[1] >> 1u) << 21u) |
        (static_cast<std::uint64_t>(q0[2] >> 1u) << 28u) |
        (static_cast<std::uint64_t>(q1[2] >> 1u) << 35u) |
        (static_cast<std::uint64_t>(q0[3] >> 1u) << 42u) |
        (static_cast<std::uint64_t>(q1[3] >> 1u) << 49u);
    blk.lo = 0x40ull | (ep56 << 7u) | (static_cast<std::uint64_t>(p0) << 63u);
    std::uint64_t hi = static_cast<std::uint64_t>(p1) |
                       (static_cast<std::uint64_t>(weights[0] & 0x7u) << 1u);
    for (std::uint32_t i = 1; i < 16u; ++i) {
        hi |= (static_cast<std::uint64_t>(weights[i] & 0xFu) << (4u * i));
    }
    blk.hi = hi;
    blk.writeBytes(dstBlock);
}

template <typename Fn>
void runBlockRowStripes(
    std::uint32_t blocksX,
    std::uint32_t blocksY,
    core::TaskGraph* optionalTaskGraph,
    Fn&& fn) noexcept {
    const std::uint64_t totalBlocks = static_cast<std::uint64_t>(blocksX) * blocksY;
    if (optionalTaskGraph == nullptr || totalBlocks < 1024ull || blocksY < 4u) {
        fn(0u, blocksY);
        return;
    }
    const std::uint32_t stripes = std::min<std::uint32_t>(blocksY, 8u);
    const std::uint32_t rowsPerStripe = (blocksY + stripes - 1u) / stripes;
    std::vector<std::future<void>> futures;
    futures.reserve(stripes);
    std::uint32_t nextUnqueuedBy = 0u;
    try {
        for (std::uint32_t k = 0u; k < stripes; ++k) {
            const std::uint32_t y0 = k * rowsPerStripe;
            const std::uint32_t y1 = std::min(blocksY, y0 + rowsPerStripe);
            if (y0 >= y1) break;
            futures.push_back(optionalTaskGraph->enqueue(
                [&fn, y0, y1]() noexcept { fn(y0, y1); }));
            nextUnqueuedBy = y1;
        }
    } catch (...) {
        for (auto& f : futures) {
            try { f.get(); } catch (...) {}
        }
        if (nextUnqueuedBy < blocksY) {
            fn(nextUnqueuedBy, blocksY);
        }
        return;
    }
    for (auto& f : futures) {
        try { f.get(); } catch (...) {}
    }
}

} // namespace

void encodeAstc4x4RgbMip(
    const std::uint8_t* rgba8Src,
    std::uint32_t width,
    std::uint32_t height,
    std::uint8_t* dstBlocks,
    core::TaskGraph* optionalTaskGraph) noexcept {
    if (!rgba8Src || !dstBlocks || width == 0u || height == 0u) return;
    const std::uint32_t blocksX = (width + 3u) / 4u;
    const std::uint32_t blocksY = (height + 3u) / 4u;
    runBlockRowStripes(blocksX, blocksY, optionalTaskGraph,
        [rgba8Src, width, height, blocksX, dstBlocks](std::uint32_t yBegin, std::uint32_t yEnd) noexcept {
            std::uint8_t texels[16 * 4];
            for (std::uint32_t by = yBegin; by < yEnd; ++by) {
                for (std::uint32_t bx = 0; bx < blocksX; ++bx) {
                    gatherRgba8Block4x4(rgba8Src, width, height, bx, by, texels, /*forceOpaqueAlpha=*/true);
                    encodeAstcSinglePlaneBlock(
                        texels, /*hasNonOpaqueAlpha=*/false,
                        dstBlocks + (static_cast<std::size_t>(by) * blocksX + bx) * 16u);
                }
            }
        });
}

void encodeAstc4x4RgbaMip(
    const std::uint8_t* rgba8Src,
    std::uint32_t width,
    std::uint32_t height,
    std::uint8_t* dstBlocks,
    core::TaskGraph* optionalTaskGraph) noexcept {
    if (!rgba8Src || !dstBlocks || width == 0u || height == 0u) return;
    const std::uint32_t blocksX = (width + 3u) / 4u;
    const std::uint32_t blocksY = (height + 3u) / 4u;
    runBlockRowStripes(blocksX, blocksY, optionalTaskGraph,
        [rgba8Src, width, height, blocksX, dstBlocks](std::uint32_t yBegin, std::uint32_t yEnd) noexcept {
            std::uint8_t texels[16 * 4];
            for (std::uint32_t by = yBegin; by < yEnd; ++by) {
                for (std::uint32_t bx = 0; bx < blocksX; ++bx) {
                    gatherRgba8Block4x4(rgba8Src, width, height, bx, by, texels, /*forceOpaqueAlpha=*/false);
                    bool anyNonOpaque = false;
                    for (std::uint32_t i = 0; i < 16u; ++i) {
                        if (texels[i * 4u + 3u] != 255u) {
                            anyNonOpaque = true;
                            break;
                        }
                    }
                    encodeAstcSinglePlaneBlock(
                        texels, anyNonOpaque,
                        dstBlocks + (static_cast<std::size_t>(by) * blocksX + bx) * 16u);
                }
            }
        });
}

void encodeEacR11G11NormalMip(
    const math::vec3* accumNormals,
    std::uint32_t width,
    std::uint32_t height,
    std::uint8_t* dstBlocks,
    core::TaskGraph* optionalTaskGraph) noexcept {
    if (!accumNormals || !dstBlocks || width == 0u || height == 0u) return;
    const std::uint32_t blocksX = (width + 3u) / 4u;
    const std::uint32_t blocksY = (height + 3u) / 4u;
    runBlockRowStripes(blocksX, blocksY, optionalTaskGraph,
        [accumNormals, width, height, blocksX, dstBlocks](std::uint32_t yBegin, std::uint32_t yEnd) noexcept {
            float nx[16];
            float ny[16];
            for (std::uint32_t by = yBegin; by < yEnd; ++by) {
                for (std::uint32_t bx = 0; bx < blocksX; ++bx) {
                    gatherNormalBlock4x4(accumNormals, width, height, bx, by, nx, ny);
                    std::uint8_t* dst = dstBlocks + (static_cast<std::size_t>(by) * blocksX + bx) * 16u;
                    encodeEacR11ChannelBlock(nx, dst);
                    encodeEacR11ChannelBlock(ny, dst + 8u);
                }
            }
        });
}

void encodeBc5NormalMip(
    const math::vec3* accumNormals,
    std::uint32_t width,
    std::uint32_t height,
    std::uint8_t* dstBlocks,
    core::TaskGraph* optionalTaskGraph) noexcept {
    if (!accumNormals || !dstBlocks || width == 0u || height == 0u) return;
    const std::uint32_t blocksX = (width + 3u) / 4u;
    const std::uint32_t blocksY = (height + 3u) / 4u;
    runBlockRowStripes(blocksX, blocksY, optionalTaskGraph,
        [accumNormals, width, height, blocksX, dstBlocks](std::uint32_t yBegin, std::uint32_t yEnd) noexcept {
            float nx[16];
            float ny[16];
            for (std::uint32_t by = yBegin; by < yEnd; ++by) {
                for (std::uint32_t bx = 0; bx < blocksX; ++bx) {
                    gatherNormalBlock4x4(accumNormals, width, height, bx, by, nx, ny);
                    std::uint8_t* dst = dstBlocks + (static_cast<std::size_t>(by) * blocksX + bx) * 16u;
                    encodeBc4ChannelBlock(nx, dst);
                    encodeBc4ChannelBlock(ny, dst + 8u);
                }
            }
        });
}

void encodeBc7RgbaMip(
    const std::uint8_t* rgba8Src,
    std::uint32_t width,
    std::uint32_t height,
    std::uint8_t* dstBlocks,
    core::TaskGraph* optionalTaskGraph) noexcept {
    if (!rgba8Src || !dstBlocks || width == 0u || height == 0u) return;
    const std::uint32_t blocksX = (width + 3u) / 4u;
    const std::uint32_t blocksY = (height + 3u) / 4u;
    runBlockRowStripes(blocksX, blocksY, optionalTaskGraph,
        [rgba8Src, width, height, blocksX, dstBlocks](std::uint32_t yBegin, std::uint32_t yEnd) noexcept {
            std::uint8_t texels[16 * 4];
            for (std::uint32_t by = yBegin; by < yEnd; ++by) {
                for (std::uint32_t bx = 0; bx < blocksX; ++bx) {
                    gatherRgba8Block4x4(rgba8Src, width, height, bx, by, texels, /*forceOpaqueAlpha=*/false);
                    encodeBc7Mode6SingleBlock(
                        texels,
                        dstBlocks + (static_cast<std::size_t>(by) * blocksX + bx) * 16u);
                }
            }
        });
}

void decodeAstc4x4BlockUnorm8(
    const std::uint8_t block[16],
    bool srgb,
    std::uint8_t outRgba8[16 * 4]) noexcept {
    const Block128 blk = Block128::fromBytes(block);
    const auto mode12 = static_cast<std::uint32_t>(blk.getBits(0u, 12u));
    if ((mode12 & 0x1FFu) == 0x1FCu) {
        // Void-extent block (Khronos DFS §23.13):
        const auto r8 = static_cast<std::uint8_t>((blk.hi >> 8u) & 0xFFu);
        const auto g8 = static_cast<std::uint8_t>((blk.hi >> 24u) & 0xFFu);
        const auto b8 = static_cast<std::uint8_t>((blk.hi >> 40u) & 0xFFu);
        const auto a8 = static_cast<std::uint8_t>((blk.hi >> 56u) & 0xFFu);
        for (std::uint32_t i = 0; i < 16u; ++i) {
            outRgba8[i * 4u + 0u] = r8;
            outRgba8[i * 4u + 1u] = g8;
            outRgba8[i * 4u + 2u] = b8;
            outRgba8[i * 4u + 3u] = a8;
        }
        return;
    }

    const auto blockMode = static_cast<std::uint32_t>(blk.getBits(0u, 11u));
    const auto cem = static_cast<std::uint32_t>(blk.getBits(13u, 4u));
    std::uint8_t e0[4] = {0u, 0u, 0u, 255u};
    std::uint8_t e1[4] = {0u, 0u, 0u, 255u};

    if (cem == 8u) {
        const auto v0 = static_cast<std::uint8_t>(blk.getBits(17u + 0u, 8u));
        const auto v1 = static_cast<std::uint8_t>(blk.getBits(17u + 8u, 8u));
        const auto v2 = static_cast<std::uint8_t>(blk.getBits(17u + 16u, 8u));
        const auto v3 = static_cast<std::uint8_t>(blk.getBits(17u + 24u, 8u));
        const auto v4 = static_cast<std::uint8_t>(blk.getBits(17u + 32u, 8u));
        const auto v5 = static_cast<std::uint8_t>(blk.getBits(17u + 40u, 8u));
        e0[0] = v0; e0[1] = v2; e0[2] = v4; e0[3] = 255u;
        e1[0] = v1; e1[1] = v3; e1[2] = v5; e1[3] = 255u;
    } else if (cem == 12u) {
        const auto v0 = static_cast<std::uint8_t>(blk.getBits(17u + 0u, 8u));
        const auto v1 = static_cast<std::uint8_t>(blk.getBits(17u + 8u, 8u));
        const auto v2 = static_cast<std::uint8_t>(blk.getBits(17u + 16u, 8u));
        const auto v3 = static_cast<std::uint8_t>(blk.getBits(17u + 24u, 8u));
        const auto v4 = static_cast<std::uint8_t>(blk.getBits(17u + 32u, 8u));
        const auto v5 = static_cast<std::uint8_t>(blk.getBits(17u + 40u, 8u));
        const auto v6 = static_cast<std::uint8_t>(blk.getBits(17u + 48u, 8u));
        const auto v7 = static_cast<std::uint8_t>(blk.getBits(17u + 56u, 8u));
        e0[0] = v0; e0[1] = v2; e0[2] = v4; e0[3] = v6;
        e1[0] = v1; e1[1] = v3; e1[2] = v5; e1[3] = v7;
    }

    const bool threeBitWeights = (blockMode == 0x053u);
    const std::uint32_t bitsPerWeight = threeBitWeights ? 3u : 2u;
    for (std::uint32_t i = 0; i < 16u; ++i) {
        std::uint32_t w = 0u;
        for (std::uint32_t b = 0; b < bitsPerWeight; ++b) {
            w |= (blk.getBit(127u - (i * bitsPerWeight + b)) << b);
        }
        const std::int32_t uq = threeBitWeights ? kAstcUqWeight3Bit[w & 7u] : kAstcUqWeight2Bit[w & 3u];
        for (std::uint32_t c = 0; c < 4u; ++c) {
            const bool srgbChan = srgb && (c < 3u);
            const std::int32_t c0 = srgbChan
                ? ((static_cast<std::int32_t>(e0[c]) << 8) | 0x80)
                : (static_cast<std::int32_t>(e0[c]) * 257);
            const std::int32_t c1 = srgbChan
                ? ((static_cast<std::int32_t>(e1[c]) << 8) | 0x80)
                : (static_cast<std::int32_t>(e1[c]) * 257);
            const std::int32_t p16 = (c0 * (64 - uq) + c1 * uq + 32) >> 6;
            outRgba8[i * 4u + c] = static_cast<std::uint8_t>(std::clamp(p16 >> 8, 0, 255));
        }
    }
}

void decodeEacR11G11BlockFloat(
    const std::uint8_t block[16],
    std::array<float, 2> outRg[16]) noexcept {
    for (std::uint32_t chan = 0; chan < 2u; ++chan) {
        const std::uint64_t word = readBigEndian64(block + chan * 8u);
        const auto base = static_cast<std::int32_t>((word >> 56u) & 0xFFu);
        const auto mult = static_cast<std::int32_t>((word >> 52u) & 0xFu);
        const auto tableIdx = static_cast<std::uint32_t>((word >> 48u) & 0xFu);
        const std::int32_t step = (mult == 0) ? 1 : (mult * 8);
        for (std::uint32_t x = 0; x < 4u; ++x) {
            for (std::uint32_t y = 0; y < 4u; ++y) {
                const std::uint32_t k = x * 4u + y;
                const auto pixIdx = static_cast<std::uint32_t>((word >> (45u - 3u * k)) & 0x7u);
                const std::int32_t val11 = std::clamp(
                    base * 8 + 4 + kEacModifierTable[tableIdx][pixIdx] * step,
                    0, 2047);
                outRg[y * 4u + x][chan] = static_cast<float>(val11) * (1.0f / 2047.0f);
            }
        }
    }
}

void decodeBc5BlockUnorm8(
    const std::uint8_t block[16],
    std::array<std::uint8_t, 2> outRg[16]) noexcept {
    for (std::uint32_t chan = 0; chan < 2u; ++chan) {
        std::uint64_t word = 0;
        for (std::uint32_t i = 0; i < 8u; ++i) {
            word |= (static_cast<std::uint64_t>(block[chan * 8u + i]) << (8u * i));
        }
        const auto e0 = static_cast<std::uint32_t>(word & 0xFFu);
        const auto e1 = static_cast<std::uint32_t>((word >> 8u) & 0xFFu);
        std::uint8_t palette[8]{};
        palette[0] = static_cast<std::uint8_t>(e0);
        palette[1] = static_cast<std::uint8_t>(e1);
        if (e0 > e1) {
            for (std::uint32_t j = 1; j <= 6u; ++j) {
                palette[j + 1u] = static_cast<std::uint8_t>(((7u - j) * e0 + j * e1 + 3u) / 7u);
            }
        } else {
            for (std::uint32_t j = 1; j <= 4u; ++j) {
                palette[j + 1u] = static_cast<std::uint8_t>(((5u - j) * e0 + j * e1 + 2u) / 5u);
            }
            palette[6] = 0u;
            palette[7] = 255u;
        }
        for (std::uint32_t i = 0; i < 16u; ++i) {
            const auto idx = static_cast<std::uint32_t>((word >> (16u + 3u * i)) & 0x7u);
            outRg[i][chan] = palette[idx];
        }
    }
}

void decodeBc7Mode6BlockUnorm8(
    const std::uint8_t block[16],
    std::uint8_t outRgba8[16 * 4]) noexcept {
    const Block128 blk = Block128::fromBytes(block);
    std::uint8_t q0[4]{};
    std::uint8_t q1[4]{};
    std::uint32_t bitPos = 7u;
    for (std::uint32_t c = 0; c < 4u; ++c) {
        q0[c] = static_cast<std::uint8_t>(blk.getBits(bitPos, 7u) << 1u);
        bitPos += 7u;
        q1[c] = static_cast<std::uint8_t>(blk.getBits(bitPos, 7u) << 1u);
        bitPos += 7u;
    }
    const auto p0 = static_cast<std::uint8_t>(blk.getBit(bitPos++));
    const auto p1 = static_cast<std::uint8_t>(blk.getBit(bitPos++));
    for (std::uint32_t c = 0; c < 4u; ++c) {
        q0[c] |= p0;
        q1[c] |= p1;
    }
    for (std::uint32_t i = 0; i < 16u; ++i) {
        const std::uint32_t bits = (i == 0u) ? 3u : 4u;
        const auto w = static_cast<std::uint32_t>(blk.getBits(bitPos, bits));
        bitPos += bits;
        const std::int32_t uq = kBc7Weight4Bit[w];
        for (std::uint32_t c = 0; c < 4u; ++c) {
            const std::int32_t interp =
                ((64 - uq) * static_cast<std::int32_t>(q0[c]) +
                 uq * static_cast<std::int32_t>(q1[c]) + 32) >> 6;
            outRgba8[i * 4u + c] = static_cast<std::uint8_t>(std::clamp(interp, 0, 255));
        }
    }
}

} // namespace mgfx::scene
