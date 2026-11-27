#pragma once

// A repeating, supersampled coverage mask for the energy grout. Coverage lives
// in alpha; RGB stays white even outside the lines, so straight-alpha mip
// filtering preserves light energy without dark fringes. The ordinary texture
// payload builder supplies the full 1024 -> 1 chain; no per-frame baking or IO.
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <stdexcept>

#include "mgfx/scene/TextureDecode.h"
#include "mgfx/scene/TexturePayload.h"

namespace mdojo::detail {

inline constexpr unsigned kHexGlowTextureEdge = 1024;
inline constexpr float kHexGlowPeriodZ = 1.7320508075688772935f;

struct HexGlowCoverage {
    std::array<mgfx::math::vec2, 6> corners{};
    float halfWidth;

    HexGlowCoverage(float radius, float width) : halfWidth(width) {
        if (!std::isfinite(radius) || !std::isfinite(width) ||
            radius <= 0.0f || radius >= 1.0f || width <= 0.0f || width >= 0.5f)
            throw std::invalid_argument("invalid hex glow coverage dimensions");
        for (unsigned k = 0; k < corners.size(); ++k) {
            const float angle = k * (3.14159265358979323846f / 3.0f);
            corners[k] = radius * mgfx::math::vec2(std::cos(angle), std::sin(angle));
        }
    }

    [[nodiscard]] bool covered(float u, float v) const {
        // Two staggered columns make one periodic 3R x sqrt(3)R lattice cell.
        // Wrap relative to each centre before testing its six original quads.
        for (unsigned column = 0; column < 2; ++column) {
            float x = 3.0f * u - 1.5f * column;
            float z = kHexGlowPeriodZ * (v - 0.5f * column);
            x -= 3.0f * std::floor(x / 3.0f + 0.5f);
            z -= kHexGlowPeriodZ * std::floor(z / kHexGlowPeriodZ + 0.5f);
            const mgfx::math::vec2 point(x, z);
            for (unsigned k = 0; k < corners.size(); ++k) {
                const auto edge = corners[(k + 1) % corners.size()] - corners[k];
                const auto relative = point - corners[k];
                const float lengthSquared = glm::dot(edge, edge);
                const float along = glm::dot(relative, edge);
                const float cross = relative.x * edge.y - relative.y * edge.x;
                if (along >= 0.0f && along <= lengthSquared &&
                    cross * cross <= halfWidth * halfWidth * lengthSquared) return true;
            }
        }
        return false;
    }
};

[[nodiscard]] inline mgfx::scene::TextureSource buildHexGlowCoverageTexture(
    float radiusFraction, float relativeHalfWidth,
    bool premultiplyRgbByCoverage = false) {
    using namespace mgfx::scene;
    const HexGlowCoverage coverage(radiusFraction, relativeHalfWidth);
    DecodedImage decoded;
    decoded.width = decoded.height = kHexGlowTextureEdge;
    decoded.ok = true;
    decoded.pixels.reset(new std::uint8_t[kHexGlowTextureEdge * kHexGlowTextureEdge * 4]);
    constexpr unsigned samples = 4;
    for (unsigned y = 0; y < kHexGlowTextureEdge; ++y) {
        for (unsigned x = 0; x < kHexGlowTextureEdge; ++x) {
            unsigned covered = 0;
            for (unsigned sy = 0; sy < samples; ++sy) {
                for (unsigned sx = 0; sx < samples; ++sx) {
                    const float u = (x + (sx + 0.5f) / samples) / kHexGlowTextureEdge;
                    const float v = (y + (sy + 0.5f) / samples) / kHexGlowTextureEdge;
                    covered += coverage.covered(u, v) ? 1u : 0u;
                }
            }
            const auto coverageByte = static_cast<std::uint8_t>(
                (covered * 255 + samples * samples / 2) / (samples * samples));
            const auto offset = (y * kHexGlowTextureEdge + x) * 4;
            const std::uint8_t rgbByte = premultiplyRgbByCoverage ? coverageByte : 255u;
            decoded.pixels[offset] = decoded.pixels[offset + 1] = decoded.pixels[offset + 2] = rgbByte;
            decoded.pixels[offset + 3] = premultiplyRgbByCoverage ? 255u : coverageByte;
        }
    }
    TextureSource texture;
    texture.sRGB = false;
    texture.role = TextureSource::Role::LinearColor;
    // Linear min/mag + Engine::adopt's linear mip interpolation and existing
    // tier-limited anisotropy filter this mask in screen space automatically.
    texture.preparedPayload = std::make_shared<const TexturePayload>(
        TexturePayload::fromDecodedRgba8(decoded, texture));
    return texture;
}

} // namespace mdojo::detail
