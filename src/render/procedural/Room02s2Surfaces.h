#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <vector>
#include <glm/geometric.hpp>

#include "mgfx/scene/Scene.h"
#include "mgfx/scene/TexturePayload.h"

namespace mdojo::procedural {

// Room02s2-only cold preparation. The inherited mesh colors contain directional
// baked illumination. These small albedo tiles add surface detail to that bake;
// the general unlit shader samples color and exits before normal/PBR/light work.
// Periodic, low-contrast bands plus linear-light mip filtering limit shimmer.
enum class Room02s2Surface : unsigned { Metal, Wood, Stone, Foliage, Crystal, Light, Count };
inline constexpr unsigned kRoom02s2TextureEdge = 128;

[[nodiscard]] inline Room02s2Surface room02s2Surface(std::string_view name) {
    if (name.find("wood") != name.npos || name.find("warm") != name.npos ||
        name.find("bamboo") != name.npos) return Room02s2Surface::Wood;
    if (name.find("stone") != name.npos || name.find("sand") != name.npos ||
        name.find("cavity") != name.npos) return Room02s2Surface::Stone;
    if (name.find("foliage") != name.npos || name.find("vine") != name.npos)
        return Room02s2Surface::Foliage;
    if (name.find("crystal") != name.npos || name.find("monolith") != name.npos ||
        name.find("mirror") != name.npos) return Room02s2Surface::Crystal;
    if (name == "Mat.007" || name == "Red Lights.001" ||
        name.find("glow") != name.npos || name.find("core") != name.npos)
        return Room02s2Surface::Light;
    return Room02s2Surface::Metal;
}

// Pure linear-light field, evaluated only during cold tile preparation. Integer
// harmonics and periodic domain warping preserve both value and slope at wraps.
// Broad variation carries the surface; restrained fine bands survive mip filtering
// without the conspicuous evenly spaced channels of the previous metal tile.
[[nodiscard]] inline float room02s2SurfaceShade(Room02s2Surface kind, float u, float v) {
    constexpr float tau = 6.28318530718f;
    const float warpU = u + 0.065f * std::sin(tau * v)
        + 0.025f * std::sin(tau * (u + v));
    const float warpV = v + 0.055f * std::sin(tau * u)
        + 0.020f * std::cos(tau * (u - v));
    const float broad = 0.55f * std::sin(tau * (warpU + warpV))
        + 0.30f * std::cos(tau * (2 * warpU - warpV))
        + 0.15f * std::sin(tau * (warpU - 3 * warpV));
    switch (kind) {
    case Room02s2Surface::Metal:
        return 0.89f + 0.055f * broad
            + 0.012f * std::cos(tau * (11 * warpV + warpU));
    case Room02s2Surface::Wood:
        return 0.87f + 0.045f * broad
            + 0.045f * std::sin(tau * (7 * warpU + 0.10f * std::sin(tau * 2 * warpV)));
    case Room02s2Surface::Stone:
        return 0.90f + 0.065f * broad
            + 0.018f * std::sin(tau * (5 * warpU + 3 * warpV));
    // Keep the already-readable leaves, crystals and emitters as the control.
    case Room02s2Surface::Foliage:
        return 0.86f + 0.09f * std::cos(tau * u)
            + 0.04f * std::cos(tau * (6 * v + 2 * u));
    case Room02s2Surface::Crystal:
        return 0.89f + 0.08f * std::cos(tau * (u + v))
            + 0.025f * std::cos(tau * (4 * u - 2 * v));
    case Room02s2Surface::Light:
        return 0.94f + 0.035f * std::cos(tau * 8 * u) * std::cos(tau * 8 * v);
    case Room02s2Surface::Count: break;
    }
    throw std::invalid_argument("invalid Room02s2 surface");
}

[[nodiscard]] inline mgfx::scene::TextureSource makeRoom02s2Surface(Room02s2Surface kind) {
    using namespace mgfx::scene;
    constexpr unsigned edge = kRoom02s2TextureEdge;
    DecodedImage image;
    image.width = image.height = edge;
    image.ok = true;
    image.pixels = DecodedImage::pixels_type(new std::uint8_t[edge * edge * 4], DecodedImage::Deleter{false});
    for (unsigned y = 0; y < edge; ++y) {
        for (unsigned x = 0; x < edge; ++x) {
            const float u = (x + 0.5f) / edge, v = (y + 0.5f) / edge;
            const float shade = room02s2SurfaceShade(kind, u, v);
            // Encode the linear modulation into sRGB; the existing sampler
            // decodes it before multiplication with baked linear vertex colors.
            const float srgb = 1.055f * std::pow(std::clamp(shade, 0.0f, 1.0f), 1.0f / 2.4f) - 0.055f;
            const auto value = static_cast<std::uint8_t>(std::lround(srgb * 255.0f));
            const auto i = (y * edge + x) * 4;
            image.pixels[i] = image.pixels[i + 1] = image.pixels[i + 2] = value;
            image.pixels[i + 3] = 255;
        }
    }
    TextureSource source;
    source.uri = "procedural://room02s2/baked-v3/surface/" + std::to_string(static_cast<unsigned>(kind));
    source.sRGB = true;
    source.role = TextureSource::Role::Color;
    source.preparedPayload = std::make_shared<const TexturePayload>(
        TexturePayload::fromDecodedRgba8(image, source));
    source.verifiedContentSha256 = std::string(source.preparedPayload->contentSha256());
    return source;
}

inline void applyRoom02s2Surfaces(mgfx::scene::Scene& scene) {
    using namespace mgfx::scene;
    if (!scene.textures.empty())
        throw std::invalid_argument("Room02s2 surfaces require the texture-free baked generator");
    // The shell already has baked lighting; the original decorator still uses
    // lit materials. Bake those prototypes once (including shared meshes), then
    // use the same cheap unlit path. This is a local sculptural light treatment,
    // independent of instance orientation, not a claim of world-space GI.
    std::vector<bool> bakeMesh(scene.meshes.size(), false);
    for (const auto& object : scene.objects) {
        if (!scene.materials.at(static_cast<std::size_t>(object.material)).unlit)
            bakeMesh.at(static_cast<std::size_t>(object.mesh)) = true;
    }
    const auto key = glm::normalize(mgfx::math::vec3(0.4f, 0.85f, 0.3f));
    for (std::size_t i = 0; i < scene.meshes.size(); ++i) {
        if (!bakeMesh[i]) continue;
        for (auto& vertex : scene.meshes[i].vertices) {
            const float length2 = glm::dot(vertex.normal, vertex.normal);
            const auto normal = length2 > 1e-10f ? vertex.normal / std::sqrt(length2)
                                                : mgfx::math::vec3(0, 1, 0);
            const float shade = 0.55f + 0.30f * std::abs(glm::dot(normal, key))
                + 0.15f * std::max(normal.y, 0.0f);
            vertex.color = mgfx::math::vec4(mgfx::math::vec3(vertex.color) * shade, vertex.color.a);
        }
    }
    // Cache only six immutable payloads; shared content IDs permit renderer reuse
    // between shell/decorations and presentation recovery. No unbounded seed cache.
    static const auto tiles = [] {
        std::array<TextureSource, static_cast<unsigned>(Room02s2Surface::Count)> result;
        for (unsigned i = 0; i < result.size(); ++i)
            result[i] = makeRoom02s2Surface(static_cast<Room02s2Surface>(i));
        return result;
    }();
    std::array<TextureIndex, static_cast<unsigned>(Room02s2Surface::Count)> indices;
    indices.fill(kNoTexture);
    for (auto& object : scene.objects) {
        auto& material = scene.materials.at(static_cast<std::size_t>(object.material));
        material.unlit = true;
        material.transmission = material.iridescenceFactor = material.anisotropyStrength = 0.0f;
        const auto family = static_cast<unsigned>(room02s2Surface(material.name));
        if (indices[family] == kNoTexture) {
            indices[family] = static_cast<TextureIndex>(scene.textures.size());
            scene.textures.push_back(tiles[family]);
        }
        material.baseColor = indices[family];
        object.castShadows = false;
    }
}

} // namespace mdojo::procedural
