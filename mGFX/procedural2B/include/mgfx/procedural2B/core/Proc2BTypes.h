#pragma once

// Foundational value types, execution tiers, and deterministic FIPS 180-4
// SHA-256 content receipt hashing for `mgfx::procedural2B`.

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <string_view>

#include "mgfx/math/Types.h"

namespace mgfx::procedural2B {

// Two-axis Orthogonal Quality/Detail Model:
//   Axis 1: Continuous FeatureDensity rho in [0.0, 2.0] (artistic richness)
//   Axis 2: Discrete PerformanceTier (GPU execution & budget envelope)
//     - Med : Quest 3 Mobile High (72/90 Hz DirectForward 4x MSAA, selective
//             3-class TexturedUnlit + CorePbr + hero ExtendedPbr, sculptural
//             vertex-baked GI/AO).
//     - High: Desktop High / Showcase (HdrComposite Stage-3 Clustered PBR,
//             100% CorePbr + ExtendedPbr, dynamic clustered punctual lights).
//     - Low : Minimal 0.5x scalar stub retained only for fast unit testing.
enum class PerformanceTier : std::uint8_t {
    Low  = 0,
    Med  = 1,
    High = 2,
};

[[nodiscard]] constexpr std::string_view performanceTierName(PerformanceTier tier) noexcept {
    switch (tier) {
        case PerformanceTier::Low:  return "low";
        case PerformanceTier::Med:  return "med";
        case PerformanceTier::High: return "high";
    }
    return "med";
}

// Multi-Modal Realization Ladder (L0 -> L3):
//   L0: Toksvig-filtered PBR + linear .a emissive-mask procedural textures
//   L1: 2.5D architectural relief extrusion, Kumiko fretwork & chamfered channels
//   L2: Full 3D Bishop-frame swept branches, culms, roots & conduits
//   L3: Living phase-animated bioluminescence & LED circuit soliton streams
enum class RealizationTier : std::uint8_t {
    L0_BakedTexture   = 0,
    L1_Relief2_5D     = 1,
    L2_Swept3D        = 2,
    L3_LivingEmissive = 3,
};

enum class SemanticMaterialRole : std::uint8_t {
    ArchitecturalBackdrop = 0, // Med -> TexturedUnlit (+ sculptural GI + .a glow); High -> CorePbr
    PrimaryDielectric     = 1, // Med -> CorePbr; High -> CorePbr (stone, sand, bark, timber, moss)
    HeroCoatOrMetal       = 2, // Med -> ExtendedPbr (bounded hero budget); High -> ExtendedPbr (lacquer, bronze, titanium)
    HeroIridescent        = 3, // Med -> ExtendedPbr (bounded hero budget); High -> ExtendedPbr (thin-film lotus, holocron)
    LivingLuminaire       = 4, // Pure / textured emissive ribbon or node (L3 living phase / arc-length pulse)
};

enum class LivingAnimationMode : std::uint8_t { ArcLengthPulse, Breathing };

struct LivingPhaseChannel {
    std::uint32_t phaseGroup = 0;      // 0..3 phase-staggered group
    math::vec3 baseEmissive{0.0f};
    float pulseAmplitude = 0.35f;
    float pulseFrequencyHz = 0.25f;
    float phaseOffsetRadians = 0.0f;
    float solitonSpeed = 0.45f;        // normalized arc-length units / sec
    float solitonWidth = 0.14f;
    // Breathing never interprets a surface texture's UV.y as arc length.
    LivingAnimationMode mode = LivingAnimationMode::ArcLengthPulse;
};

struct ContentReceipt {
    std::string worldId;
    std::uint64_t masterSeed = 0;
    PerformanceTier tier = PerformanceTier::Med;
    float featureDensity = 1.0f;

    std::size_t meshCount = 0;
    std::size_t objectCount = 0;
    std::size_t totalVertices = 0;
    std::size_t totalTriangles = 0;
    std::size_t instancedObjectCount = 0;
    std::size_t totalInstances = 0;
    std::size_t meshChunkCount = 0;

    std::size_t textureCount = 0;
    std::size_t totalTextureBytes = 0;

    std::uint32_t texturedUnlitMaterials = 0;
    std::uint32_t corePbrMaterials = 0;
    std::uint32_t extendedPbrMaterials = 0;
    std::uint32_t punctualLightCount = 0;
    std::uint32_t livingObjectCount = 0;

    float minKeepoutClearanceMeters = 0.0f;
    bool sceneValidationPassed = false;
    std::size_t validationErrorCount = 0;
    std::size_t validationWarningCount = 0;

    std::string contentSha256;
};

// Self-contained FIPS 180-4 SHA-256 helper for deterministic recipe/geometry/texture receipts.
class Sha256Hasher {
public:
    Sha256Hasher() noexcept { reset(); }

    void reset() noexcept {
        m_state = {
            0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
            0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
        };
        m_totalBytes = 0;
        m_bufLen = 0;
    }

    void update(const void* data, std::size_t len) noexcept {
        const auto* bytes = static_cast<const std::uint8_t*>(data);
        m_totalBytes += len;
        std::size_t offset = 0;
        if (m_bufLen > 0) {
            while (offset < len && m_bufLen < 64u) {
                m_buffer[m_bufLen++] = bytes[offset++];
            }
            if (m_bufLen == 64u) {
                processBlock(m_buffer.data());
                m_bufLen = 0;
            }
        }
        while (offset + 64u <= len) {
            processBlock(bytes + offset);
            offset += 64u;
        }
        const std::size_t rem = len - offset;
        if (rem > 0u && rem <= 64u - m_bufLen) {
            std::memcpy(m_buffer.data() + m_bufLen, bytes + offset, rem);
            m_bufLen += rem;
        }
    }

    void updateString(std::string_view s) noexcept {
        update(s.data(), s.size());
    }

    template <typename T>
    void updatePod(const T& pod) noexcept {
        static_assert(std::is_trivially_copyable_v<T>);
        update(&pod, sizeof(T));
    }

    // Producing the owning string may allocate. Let a failed cold preparation
    // unwind to its caller instead of terminating a usable presentation.
    [[nodiscard]] std::string finalizeHex() {
        const std::uint64_t bitLen = m_totalBytes * 8ull;
        const std::uint8_t padStart = 0x80u;
        update(&padStart, 1u);
        const std::uint8_t zero = 0x00u;
        while (m_bufLen != 56u) {
            update(&zero, 1u);
        }
        std::uint8_t lenBytes[8];
        for (int i = 0; i < 8; ++i) {
            lenBytes[7 - i] = static_cast<std::uint8_t>((bitLen >> (i * 8)) & 0xFFu);
        }
        update(lenBytes, 8u);

        static constexpr char kHex[] = "0123456789abcdef";
        std::string out;
        out.resize(64u);
        for (std::size_t i = 0; i < 8u; ++i) {
            const std::uint32_t word = m_state[i];
            for (std::size_t b = 0; b < 4u; ++b) {
                const std::uint8_t byte =
                    static_cast<std::uint8_t>((word >> ((3u - b) * 8u)) & 0xFFu);
                out[(i * 4u + b) * 2u + 0u] = kHex[(byte >> 4u) & 0x0Fu];
                out[(i * 4u + b) * 2u + 1u] = kHex[byte & 0x0Fu];
            }
        }
        return out;
    }

private:
    [[nodiscard]] static constexpr std::uint32_t rotr(std::uint32_t x, std::uint32_t n) noexcept {
        return (x >> n) | (x << (32u - n));
    }

    void processBlock(const std::uint8_t* block) noexcept {
        static constexpr std::array<std::uint32_t, 64> kTable = {
            0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
            0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
            0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
            0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
            0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
            0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
            0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
            0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
        };

        std::array<std::uint32_t, 64> w{};
        for (std::size_t i = 0; i < 16u; ++i) {
            w[i] = (static_cast<std::uint32_t>(block[i * 4u + 0u]) << 24u) |
                   (static_cast<std::uint32_t>(block[i * 4u + 1u]) << 16u) |
                   (static_cast<std::uint32_t>(block[i * 4u + 2u]) << 8u) |
                   (static_cast<std::uint32_t>(block[i * 4u + 3u]));
        }
        for (std::size_t i = 16u; i < 64u; ++i) {
            const std::uint32_t s0 = rotr(w[i - 15u], 7u) ^ rotr(w[i - 15u], 18u) ^ (w[i - 15u] >> 3u);
            const std::uint32_t s1 = rotr(w[i - 2u], 17u) ^ rotr(w[i - 2u], 19u) ^ (w[i - 2u] >> 10u);
            w[i] = w[i - 16u] + s0 + w[i - 7u] + s1;
        }

        std::uint32_t a = m_state[0];
        std::uint32_t b = m_state[1];
        std::uint32_t c = m_state[2];
        std::uint32_t d = m_state[3];
        std::uint32_t e = m_state[4];
        std::uint32_t f = m_state[5];
        std::uint32_t g = m_state[6];
        std::uint32_t h = m_state[7];

        for (std::size_t i = 0; i < 64u; ++i) {
            const std::uint32_t S1 = rotr(e, 6u) ^ rotr(e, 11u) ^ rotr(e, 25u);
            const std::uint32_t ch = (e & f) ^ ((~e) & g);
            const std::uint32_t temp1 = h + S1 + ch + kTable[i] + w[i];
            const std::uint32_t S0 = rotr(a, 2u) ^ rotr(a, 13u) ^ rotr(a, 22u);
            const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const std::uint32_t temp2 = S0 + maj;

            h = g;
            g = f;
            f = e;
            e = d + temp1;
            d = c;
            c = b;
            b = a;
            a = temp1 + temp2;
        }

        m_state[0] += a;
        m_state[1] += b;
        m_state[2] += c;
        m_state[3] += d;
        m_state[4] += e;
        m_state[5] += f;
        m_state[6] += g;
        m_state[7] += h;
    }

    std::array<std::uint32_t, 8> m_state{};
    std::array<std::uint8_t, 64> m_buffer{};
    std::uint64_t m_totalBytes = 0;
    std::size_t m_bufLen = 0;
};

[[nodiscard]] inline std::string sha256Hex(std::span<const std::uint8_t> bytes) {
    Sha256Hasher h;
    h.update(bytes.data(), bytes.size());
    return h.finalizeHex();
}

[[nodiscard]] inline std::string sha256Hex(std::string_view text) {
    Sha256Hasher h;
    h.updateString(text);
    return h.finalizeHex();
}

} // namespace mgfx::procedural2B
