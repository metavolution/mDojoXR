#pragma once

// Immutable CPU texture payload prepared before Vulkan publication.
//
// The renderer should not discover texture structure while recording a frame.
// This value object therefore owns one complete byte payload plus an explicit
// mip table. `Engine::adopt` can validate it, allocate the exact image shape,
// upload every mip in one transfer transaction, and only then publish material
// descriptors.
//
// Today the builder below produces filtered RGBA8 payloads from stb-decoded
// images. The representation is intentionally independent of Vulkan so a later
// KTX2/native-compressed loader can add formats without moving asset parsing into
// the backend.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "mgfx/scene/Scene.h"
#include "mgfx/scene/TextureDecode.h"
#include "mgfx/scene/TextureMipLevels.h"

namespace mgfx::scene {

enum class TexturePayloadFormat : std::uint8_t {
    Rgba8Unorm,
    Rgba8Srgb,
    Bc5Unorm,
    Bc7Unorm,
    Bc7Srgb,
    Astc4x4Unorm,
    Astc4x4Srgb,
    Astc6x6Unorm,
    Astc6x6Srgb,
    EacR11G11Unorm,
};

// CPU-layer normal-map mip representation semantic. Kept independent of Vulkan
// and MaterialLibrary headers so scene preparation stays layer-clean.
//   * Direction: each mip level stores renormalized unit tangent normals.
//   * Rgba8Mean: base stores unit tangent normals; mip levels 1..N store the
//                unnormalized mean of unit tangent normals so length carries
//                unresolved normal variance for specular roughness AA.
enum class TextureNormalEncoding : std::uint8_t {
    Direction = 0,
    Rgba8Mean = 1,
};

struct TextureMipSlice {
    std::uint32_t level = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::size_t offset = 0;
    std::size_t size = 0;
};

struct TexturePayloadValidation {
    bool ok = false;
    std::string diagnostic;
};

class TexturePayload {
public:
    TexturePayload(TexturePayload&&) noexcept = default;
    TexturePayload& operator=(TexturePayload&&) noexcept = default;
    TexturePayload(const TexturePayload&) = delete;
    TexturePayload& operator=(const TexturePayload&) = delete;

    // Build a base-only payload for disabled mip filtering, or a complete 2D
    // mip chain otherwise, from an RGBA8 decode result. Filtering is
    // semantic rather than byte-blind:
    //   * sRGB colour is averaged in linear light;
    //   * normal-map vectors are averaged and renormalized;
    //   * anisotropy direction is averaged as a signed vector;
    //   * scalar/linear data is averaged directly.
    // Decode failure still produces a valid one-pixel role-appropriate identity
    // payload, preserving the engine's fail-soft texture contract.
    [[nodiscard]] static TexturePayload fromDecodedRgba8(
        const DecodedImage& decoded,
        const TextureSource& source,
        TextureNormalEncoding normalEncoding = TextureNormalEncoding::Direction);

    // Admission seam for host-cooked/native payloads. Parsers such as a later
    // KTX2 reader stay outside the renderer: they provide bytes + mip records.
    // The factory accepts a base-only payload or a complete chain and validates
    // exact block sizes/extents before a payload reaches the Vulkan backend.
    [[nodiscard]] static TexturePayload fromPreparedMipData(
        TexturePayloadFormat format,
        TextureSource::Role role,
        std::uint32_t width,
        std::uint32_t height,
        std::vector<std::uint8_t> bytes,
        std::vector<TextureMipSlice> mips,
        TextureNormalEncoding normalEncoding = TextureNormalEncoding::Direction);

    [[nodiscard]] TexturePayloadFormat format() const noexcept { return m_format; }
    [[nodiscard]] TextureSource::Role role() const noexcept { return m_role; }
    [[nodiscard]] TextureNormalEncoding normalEncoding() const noexcept {
        return m_normalEncoding;
    }
    [[nodiscard]] std::uint32_t width() const noexcept { return m_width; }
    [[nodiscard]] std::uint32_t height() const noexcept { return m_height; }
    [[nodiscard]] std::uint32_t mipLevels() const noexcept {
        return static_cast<std::uint32_t>(m_mips.size());
    }
    [[nodiscard]] bool sourceDecodeSucceeded() const noexcept {
        return m_sourceDecodeSucceeded;
    }
    [[nodiscard]] std::span<const std::uint8_t> bytes() const noexcept {
        return m_bytes;
    }
    [[nodiscard]] std::span<const TextureMipSlice> mips() const noexcept {
        return m_mips;
    }
    // SHA-256 of the exact contiguous cooked mip bytes, computed once by the
    // factory after validation. Format/extent/role remain separate semantics;
    // this is neither the encoded file digest nor native image readback.
    // The view borrows this immutable payload. Moved-from payloads offer no ID.
    [[nodiscard]] std::string_view contentSha256() const noexcept {
        return m_bytes.empty() || m_mips.empty()
            ? std::string_view{} : std::string_view{m_contentSha256};
    }

private:
    TexturePayload() = default;

    TexturePayloadFormat m_format = TexturePayloadFormat::Rgba8Unorm;
    TextureSource::Role m_role = TextureSource::Role::Color;
    TextureNormalEncoding m_normalEncoding = TextureNormalEncoding::Direction;
    std::uint32_t m_width = 0;
    std::uint32_t m_height = 0;
    bool m_sourceDecodeSucceeded = false;
    std::vector<std::uint8_t> m_bytes;
    std::vector<TextureMipSlice> m_mips;
    std::string m_contentSha256;

    friend TexturePayloadValidation validateTexturePayload(
        const TexturePayload& payload);
};

[[nodiscard]] TexturePayloadValidation validateTexturePayload(
    const TexturePayload& payload);

// A sampler requesting mip selection must have the complete chain. A 1x1
// base-only image is already complete.
[[nodiscard]] inline bool texturePayloadSupportsMipFilter(
    const TexturePayload& payload, TextureSource::MipFilter mip) noexcept {
    const auto fullLevels = fullTextureMipLevels(payload.width(), payload.height());
    const auto levels = payload.mipLevels();
    if (fullLevels == 0 || levels == 0 || payload.bytes().empty() ||
        (levels != 1 && levels != fullLevels)) return false;
    switch (mip) {
        case TextureSource::MipFilter::Disabled: return true;
        case TextureSource::MipFilter::Linear:
        case TextureSource::MipFilter::Nearest: return levels == fullLevels;
    }
    return false;
}

[[nodiscard]] const char* texturePayloadFormatName(
    TexturePayloadFormat format) noexcept;

[[nodiscard]] bool texturePayloadIsSrgb(TexturePayloadFormat format) noexcept;
[[nodiscard]] bool texturePayloadIsBlockCompressed(TexturePayloadFormat format) noexcept;

// Exact storage footprint for one mip in the immutable payload ABI. This is
// intentionally exposed above Vulkan so bounded authoring/package parsers can
// validate native BC/ASTC mip tables before reading payload bytes.
[[nodiscard]] std::size_t texturePayloadMipByteCount(
    TexturePayloadFormat format,
    std::uint32_t width,
    std::uint32_t height);

}  // namespace mgfx::scene
