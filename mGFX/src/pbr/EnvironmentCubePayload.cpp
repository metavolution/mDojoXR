#include "mgfx/pbr/EnvironmentCubePayload.h"

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace mgfx::pbr {
namespace {

constexpr std::size_t kRgba16fBytesPerTexel = 8u;
constexpr std::uint32_t kMaxCubeEdge = 4096u;
constexpr std::uint32_t kMaxMipLevels = 16u;

[[nodiscard]] bool checkedFaceBytes(std::uint32_t edge, std::size_t& out) noexcept {
    if (edge == 0 || edge > kMaxCubeEdge) return false;
    const std::size_t e = static_cast<std::size_t>(edge);
    if (e > std::numeric_limits<std::size_t>::max() / e) return false;
    const std::size_t texels = e * e;
    if (texels > std::numeric_limits<std::size_t>::max() / kRgba16fBytesPerTexel) {
        return false;
    }
    out = texels * kRgba16fBytesPerTexel;
    return true;
}

[[nodiscard]] bool checkedAdd(std::size_t value, std::size_t& total) noexcept {
    if (value > std::numeric_limits<std::size_t>::max() - total) return false;
    total += value;
    return true;
}

}  // namespace

std::size_t environmentCubePayloadByteCount(
    std::uint32_t irradianceEdge,
    std::uint32_t radianceEdge,
    std::uint32_t radianceMipLevels) {
    if (radianceMipLevels == 0 || radianceMipLevels > kMaxMipLevels) {
        throw std::invalid_argument("environment cube radiance mip count is out of range");
    }

    std::size_t faceBytes = 0;
    std::size_t total = 0;
    if (!checkedFaceBytes(irradianceEdge, faceBytes) ||
        faceBytes > std::numeric_limits<std::size_t>::max() / 6u ||
        !checkedAdd(faceBytes * 6u, total)) {
        throw std::overflow_error("environment irradiance payload byte count overflow");
    }

    for (std::uint32_t mip = 0; mip < radianceMipLevels; ++mip) {
        const std::uint32_t edge = std::max(1u, radianceEdge >> mip);
        if (!checkedFaceBytes(edge, faceBytes) ||
            faceBytes > std::numeric_limits<std::size_t>::max() / 6u ||
            !checkedAdd(faceBytes * 6u, total)) {
            throw std::overflow_error("environment radiance payload byte count overflow");
        }
    }
    return total;
}

EnvironmentCubePayload EnvironmentCubePayload::fromCanonicalRgba16f(
    std::uint32_t irradianceEdge,
    std::uint32_t radianceEdge,
    std::uint32_t radianceMipLevels,
    std::vector<std::uint8_t> bytes) {
    EnvironmentCubePayload payload;
    payload.m_irradianceEdge = irradianceEdge;
    payload.m_radianceEdge = radianceEdge;
    payload.m_radianceMipLevels = radianceMipLevels;
    payload.m_bytes = std::move(bytes);

    const EnvironmentCubePayloadValidation validation =
        validateEnvironmentCubePayload(payload);
    if (!validation.ok) {
        throw std::invalid_argument(validation.diagnostic);
    }
    return payload;
}

EnvironmentCubePayloadValidation validateEnvironmentCubePayload(
    const EnvironmentCubePayload& payload) noexcept {
    EnvironmentCubePayloadValidation out;
    if (payload.m_irradianceEdge == 0 || payload.m_radianceEdge == 0) {
        out.diagnostic = "environment cube edges must be non-zero";
        return out;
    }
    if (payload.m_irradianceEdge > kMaxCubeEdge ||
        payload.m_radianceEdge > kMaxCubeEdge) {
        out.diagnostic = "environment cube edge exceeds bounded payload limit";
        return out;
    }
    if (payload.m_radianceMipLevels == 0 ||
        payload.m_radianceMipLevels > kMaxMipLevels) {
        out.diagnostic = "environment cube radiance mip count is out of range";
        return out;
    }

    // A mip chain may be intentionally shorter than log2(edge)+1, but it may
    // not continue emitting duplicate 1x1 levels forever. Bound the useful
    // chain to the full mathematical pyramid.
    std::uint32_t maxUsefulMips = 1;
    for (std::uint32_t edge = payload.m_radianceEdge; edge > 1; edge >>= 1u) {
        ++maxUsefulMips;
    }
    if (payload.m_radianceMipLevels > maxUsefulMips) {
        out.diagnostic = "environment cube radiance mip count exceeds full pyramid";
        return out;
    }

    try {
        const std::size_t expected = environmentCubePayloadByteCount(
            payload.m_irradianceEdge,
            payload.m_radianceEdge,
            payload.m_radianceMipLevels);
        if (payload.m_bytes.size() != expected) {
            out.diagnostic = "environment cube payload byte count does not match dimensions";
            return out;
        }
    } catch (...) {
        out.diagnostic = "environment cube payload dimensions overflow byte accounting";
        return out;
    }

    out.ok = true;
    return out;
}

}  // namespace mgfx::pbr
