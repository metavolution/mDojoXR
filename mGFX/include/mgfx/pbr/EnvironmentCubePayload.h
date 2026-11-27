#pragma once

// Immutable CPU payload for a fully prepared image-based-lighting environment.
//
// The payload is deliberately renderer-agnostic: authoring/offline tools decide
// where the radiance came from, while mGFX only receives two already-prefiltered
// cube products in one canonical byte layout:
//
//   irradiance face 0..5 (single mip)
//   radiance mip 0 face 0..5
//   radiance mip 1 face 0..5
//   ...
//
// Every texel is linear RGBA16F (8 bytes). This exactly matches IBLPass's
// sampled cube ABI, so a static authored room reflection can be published
// without teaching the renderer anything about rooms, probes, or product art.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace mgfx::pbr {

struct EnvironmentCubePayloadValidation {
    bool ok = false;
    std::string diagnostic;
};

class EnvironmentCubePayload {
public:
    EnvironmentCubePayload(EnvironmentCubePayload&&) noexcept = default;
    EnvironmentCubePayload& operator=(EnvironmentCubePayload&&) noexcept = default;
    EnvironmentCubePayload(const EnvironmentCubePayload&) = delete;
    EnvironmentCubePayload& operator=(const EnvironmentCubePayload&) = delete;

    [[nodiscard]] static EnvironmentCubePayload fromCanonicalRgba16f(
        std::uint32_t irradianceEdge,
        std::uint32_t radianceEdge,
        std::uint32_t radianceMipLevels,
        std::vector<std::uint8_t> bytes);

    [[nodiscard]] std::uint32_t irradianceEdge() const noexcept {
        return m_irradianceEdge;
    }
    [[nodiscard]] std::uint32_t radianceEdge() const noexcept {
        return m_radianceEdge;
    }
    [[nodiscard]] std::uint32_t radianceMipLevels() const noexcept {
        return m_radianceMipLevels;
    }
    [[nodiscard]] std::span<const std::uint8_t> bytes() const noexcept {
        return m_bytes;
    }

private:
    EnvironmentCubePayload() = default;

    std::uint32_t m_irradianceEdge = 0;
    std::uint32_t m_radianceEdge = 0;
    std::uint32_t m_radianceMipLevels = 0;
    std::vector<std::uint8_t> m_bytes;

    friend EnvironmentCubePayloadValidation validateEnvironmentCubePayload(
        const EnvironmentCubePayload& payload) noexcept;
};

[[nodiscard]] std::size_t environmentCubePayloadByteCount(
    std::uint32_t irradianceEdge,
    std::uint32_t radianceEdge,
    std::uint32_t radianceMipLevels);

[[nodiscard]] EnvironmentCubePayloadValidation validateEnvironmentCubePayload(
    const EnvironmentCubePayload& payload) noexcept;

}  // namespace mgfx::pbr
