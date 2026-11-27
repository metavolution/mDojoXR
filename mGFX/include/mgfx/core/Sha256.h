#pragma once

// One dependency-free SHA-256 implementation for cold CPU content identity.
// Moved from the product asset-digest owner so immutable mGFX payloads and
// product file/span digests use the same algorithm without a reverse dependency.
// Each instance consumes bytes in order and is finalized once. No filesystem,
// native resource, global cache or authentication policy belongs here.

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>

namespace mgfx::core {

class Sha256 final {
public:
    void update(const std::uint8_t* data, std::size_t size) {
        constexpr std::uint64_t kMaxSha256Bytes =
            std::numeric_limits<std::uint64_t>::max() / 8u;
        if (size > kMaxSha256Bytes - m_totalBytes) {
            throw std::runtime_error("asset is too large for SHA-256 length accounting");
        }
        m_totalBytes += static_cast<std::uint64_t>(size);
        for (std::size_t i = 0; i < size; ++i) {
            m_buffer[m_bufferSize++] = data[i];
            if (m_bufferSize == m_buffer.size()) {
                transform(m_buffer.data());
                m_bufferSize = 0;
            }
        }
    }

    [[nodiscard]] std::array<std::uint8_t, 32> finish() {
        const std::uint64_t bitLength = m_totalBytes * 8u;

        m_buffer[m_bufferSize++] = 0x80u;
        if (m_bufferSize > 56u) {
            while (m_bufferSize < 64u) m_buffer[m_bufferSize++] = 0u;
            transform(m_buffer.data());
            m_bufferSize = 0;
        }
        while (m_bufferSize < 56u) m_buffer[m_bufferSize++] = 0u;
        for (int shift = 56; shift >= 0; shift -= 8) {
            m_buffer[m_bufferSize++] =
                static_cast<std::uint8_t>((bitLength >> shift) & 0xffu);
        }
        transform(m_buffer.data());
        m_bufferSize = 0;

        std::array<std::uint8_t, 32> digest{};
        for (std::size_t i = 0; i < m_state.size(); ++i) {
            digest[i * 4 + 0] = static_cast<std::uint8_t>(m_state[i] >> 24u);
            digest[i * 4 + 1] = static_cast<std::uint8_t>(m_state[i] >> 16u);
            digest[i * 4 + 2] = static_cast<std::uint8_t>(m_state[i] >> 8u);
            digest[i * 4 + 3] = static_cast<std::uint8_t>(m_state[i]);
        }
        return digest;
    }

private:
    static constexpr std::array<std::uint32_t, 64> kRoundConstants = {
        0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
        0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
        0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
        0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
        0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
        0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
        0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
        0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
        0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
        0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
        0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
        0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
        0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
        0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
        0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
        0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
    };

    static constexpr std::uint32_t rotateRight(std::uint32_t value, unsigned bits) noexcept {
        return (value >> bits) | (value << (32u - bits));
    }

    void transform(const std::uint8_t* block) noexcept {
        std::array<std::uint32_t, 64> words{};
        for (std::size_t i = 0; i < 16; ++i) {
            const std::size_t j = i * 4;
            words[i] = (static_cast<std::uint32_t>(block[j + 0]) << 24u) |
                       (static_cast<std::uint32_t>(block[j + 1]) << 16u) |
                       (static_cast<std::uint32_t>(block[j + 2]) << 8u) |
                        static_cast<std::uint32_t>(block[j + 3]);
        }
        for (std::size_t i = 16; i < words.size(); ++i) {
            const std::uint32_t s0 = rotateRight(words[i - 15], 7u) ^
                                     rotateRight(words[i - 15], 18u) ^
                                     (words[i - 15] >> 3u);
            const std::uint32_t s1 = rotateRight(words[i - 2], 17u) ^
                                     rotateRight(words[i - 2], 19u) ^
                                     (words[i - 2] >> 10u);
            words[i] = words[i - 16] + s0 + words[i - 7] + s1;
        }

        std::uint32_t a = m_state[0];
        std::uint32_t b = m_state[1];
        std::uint32_t c = m_state[2];
        std::uint32_t d = m_state[3];
        std::uint32_t e = m_state[4];
        std::uint32_t f = m_state[5];
        std::uint32_t g = m_state[6];
        std::uint32_t h = m_state[7];

        for (std::size_t i = 0; i < words.size(); ++i) {
            const std::uint32_t sum1 = rotateRight(e, 6u) ^ rotateRight(e, 11u) ^
                                       rotateRight(e, 25u);
            const std::uint32_t choose = (e & f) ^ ((~e) & g);
            const std::uint32_t temp1 =
                h + sum1 + choose + kRoundConstants[i] + words[i];
            const std::uint32_t sum0 = rotateRight(a, 2u) ^ rotateRight(a, 13u) ^
                                       rotateRight(a, 22u);
            const std::uint32_t majority = (a & b) ^ (a & c) ^ (b & c);
            const std::uint32_t temp2 = sum0 + majority;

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

    std::array<std::uint32_t, 8> m_state = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
    };
    std::array<std::uint8_t, 64> m_buffer{};
    std::size_t m_bufferSize = 0;
    std::uint64_t m_totalBytes = 0;
};

[[nodiscard]] inline std::string sha256DigestHex(
    const std::array<std::uint8_t, 32>& digest) {
    constexpr char kHex[] = "0123456789abcdef";
    std::string text(64, '0');
    for (std::size_t i = 0; i < digest.size(); ++i) {
        text[i * 2] = kHex[digest[i] >> 4u];
        text[i * 2 + 1] = kHex[digest[i] & 0x0fu];
    }
    return text;
}

[[nodiscard]] inline std::string sha256Hex(std::span<const std::uint8_t> bytes) {
    Sha256 hash;
    if (!bytes.empty()) hash.update(bytes.data(), bytes.size());
    return sha256DigestHex(hash.finish());
}

}  // namespace mgfx::core
