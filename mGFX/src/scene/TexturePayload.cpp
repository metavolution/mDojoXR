#include "mgfx/scene/TexturePayload.h"
#include "mgfx/scene/TextureMipChain.h"
#include "mgfx/core/Sha256.h"
#include "TexturePreparationWorkspace.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace mgfx::scene {
namespace {

constexpr std::size_t kRgba8BytesPerTexel = 4;

struct FormatBlock {
    std::uint32_t width = 1;
    std::uint32_t height = 1;
    std::size_t bytes = 4;
};

FormatBlock formatBlock(TexturePayloadFormat format) {
    switch (format) {
        case TexturePayloadFormat::Rgba8Unorm:
        case TexturePayloadFormat::Rgba8Srgb:
            return {1, 1, 4};
        case TexturePayloadFormat::Bc5Unorm:
        case TexturePayloadFormat::Bc7Unorm:
        case TexturePayloadFormat::Bc7Srgb:
        case TexturePayloadFormat::Astc4x4Unorm:
        case TexturePayloadFormat::Astc4x4Srgb:
        case TexturePayloadFormat::EacR11G11Unorm:
            return {4, 4, 16};
        case TexturePayloadFormat::Astc6x6Unorm:
        case TexturePayloadFormat::Astc6x6Srgb:
            return {6, 6, 16};
    }
    throw std::invalid_argument("unknown texture payload format");
}

std::size_t checkedMipByteCount(TexturePayloadFormat format,
                                std::uint32_t width,
                                std::uint32_t height) {
    if (width == 0 || height == 0) {
        throw std::invalid_argument("texture payload extent must be non-zero");
    }
    const auto block = formatBlock(format);
    const std::uint64_t blocksX =
        (static_cast<std::uint64_t>(width) + block.width - 1u) / block.width;
    const std::uint64_t blocksY =
        (static_cast<std::uint64_t>(height) + block.height - 1u) / block.height;
    // Check before multiplying: RGBA8 at UINT32_MAX x UINT32_MAX overflows
    // even uint64_t, so checking a wrapped final product cannot admit safely.
    const auto limit = std::numeric_limits<std::size_t>::max();
    if (blocksX > limit / block.bytes) {
        throw std::overflow_error("texture payload byte count overflows host size_t");
    }
    const auto rowBytes = static_cast<std::size_t>(blocksX) * block.bytes;
    if (blocksY > limit / rowBytes) {
        throw std::overflow_error("texture payload byte count overflows host size_t");
    }
    return rowBytes * static_cast<std::size_t>(blocksY);
}

std::size_t checkedRgba8ByteCount(std::uint32_t width, std::uint32_t height) {
    return checkedMipByteCount(TexturePayloadFormat::Rgba8Unorm, width, height);
}

float clamp01(float v) noexcept {
    return std::clamp(v, 0.0f, 1.0f);
}

float byteToUnit(std::uint8_t v) noexcept {
    return static_cast<float>(v) / 255.0f;
}

std::uint8_t unitToByte(float v) noexcept {
    return static_cast<std::uint8_t>(std::lround(clamp01(v) * 255.0f));
}

float srgbToLinear(float c) noexcept {
    c = clamp01(c);
    return c <= 0.04045f
        ? c / 12.92f
        : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

float linearToSrgb(float c) noexcept {
    c = clamp01(c);
    return c <= 0.0031308f
        ? c * 12.92f
        : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

std::array<std::uint8_t, 4> decodeFailurePixel(TextureSource::Role role) noexcept {
    switch (role) {
        case TextureSource::Role::Normal:
            // Tangent-space +Z, i.e. identity normal perturbation.
            return {128u, 128u, 255u, 255u};
        case TextureSource::Role::Anisotropy:
            // +X tangent direction and unit strength multiplier. The material's
            // scalar anisotropy factor still owns whether the lobe is enabled.
            return {255u, 128u, 255u, 255u};
        case TextureSource::Role::Color:
        case TextureSource::Role::LinearColor:
        case TextureSource::Role::ScalarData:
        default:
            // White is the multiplicative identity for colour/factor textures.
            return {255u, 255u, 255u, 255u};
    }
}

struct FloatPixel {
    float c[4] = {0.0f, 0.0f, 0.0f, 0.0f};
};

FloatPixel decodeForFiltering(const std::uint8_t* rgba,
                              TexturePayloadFormat format,
                              TextureSource::Role role) noexcept {
    FloatPixel out;
    if (role == TextureSource::Role::Normal) {
        out.c[0] = byteToUnit(rgba[0]) * 2.0f - 1.0f;
        out.c[1] = byteToUnit(rgba[1]) * 2.0f - 1.0f;
        out.c[2] = byteToUnit(rgba[2]) * 2.0f - 1.0f;
        out.c[3] = byteToUnit(rgba[3]);
        return out;
    }
    if (role == TextureSource::Role::Anisotropy) {
        out.c[0] = byteToUnit(rgba[0]) * 2.0f - 1.0f;
        out.c[1] = byteToUnit(rgba[1]) * 2.0f - 1.0f;
        out.c[2] = byteToUnit(rgba[2]);
        out.c[3] = byteToUnit(rgba[3]);
        return out;
    }

    for (int i = 0; i < 4; ++i) out.c[i] = byteToUnit(rgba[i]);
    if (format == TexturePayloadFormat::Rgba8Srgb) {
        out.c[0] = srgbToLinear(out.c[0]);
        out.c[1] = srgbToLinear(out.c[1]);
        out.c[2] = srgbToLinear(out.c[2]);
    }
    return out;
}

void encodeFiltered(const FloatPixel& in,
                    TexturePayloadFormat format,
                    TextureSource::Role role,
                    std::uint8_t* rgba) noexcept {
    FloatPixel p = in;
    if (role == TextureSource::Role::Normal) {
        const float len2 = p.c[0] * p.c[0] + p.c[1] * p.c[1] + p.c[2] * p.c[2];
        if (len2 > 1e-12f) {
            const float invLen = 1.0f / std::sqrt(len2);
            p.c[0] *= invLen;
            p.c[1] *= invLen;
            p.c[2] *= invLen;
        } else {
            p.c[0] = 0.0f;
            p.c[1] = 0.0f;
            p.c[2] = 1.0f;
        }
        rgba[0] = unitToByte(p.c[0] * 0.5f + 0.5f);
        rgba[1] = unitToByte(p.c[1] * 0.5f + 0.5f);
        rgba[2] = unitToByte(p.c[2] * 0.5f + 0.5f);
        rgba[3] = unitToByte(p.c[3]);
        return;
    }
    if (role == TextureSource::Role::Anisotropy) {
        const float len2 = p.c[0] * p.c[0] + p.c[1] * p.c[1];
        if (len2 > 1e-12f) {
            const float invLen = 1.0f / std::sqrt(len2);
            p.c[0] *= invLen;
            p.c[1] *= invLen;
        } else {
            // Direction is undefined when opposing source directions cancel.
            // Resolve deterministically to +X rather than emitting (0,0), which
            // a shader-side normalize could turn into NaN.
            p.c[0] = 1.0f;
            p.c[1] = 0.0f;
        }
        rgba[0] = unitToByte(p.c[0] * 0.5f + 0.5f);
        rgba[1] = unitToByte(p.c[1] * 0.5f + 0.5f);
        rgba[2] = unitToByte(p.c[2]);
        rgba[3] = unitToByte(p.c[3]);
        return;
    }

    if (format == TexturePayloadFormat::Rgba8Srgb) {
        p.c[0] = linearToSrgb(p.c[0]);
        p.c[1] = linearToSrgb(p.c[1]);
        p.c[2] = linearToSrgb(p.c[2]);
    }
    for (int i = 0; i < 4; ++i) rgba[i] = unitToByte(p.c[i]);
}

void downsampleBox(const std::uint8_t* source,
                   std::uint32_t sourceWidth,
                   std::uint32_t sourceHeight,
                   std::uint8_t* destination,
                   std::uint32_t destinationWidth,
                   std::uint32_t destinationHeight,
                   TexturePayloadFormat format,
                   TextureSource::Role role) {
    // Area-weighted box filtering handles odd extents correctly (for example
    // 3 -> 1 averages all three source texels instead of silently discarding
    // one). This runs during asset preparation, so correctness is preferable to
    // a branch-minimal 2x2 approximation in the frame path.
    for (std::uint32_t dy = 0; dy < destinationHeight; ++dy) {
        const double sy0 = static_cast<double>(dy) * sourceHeight / destinationHeight;
        const double sy1 = static_cast<double>(dy + 1u) * sourceHeight / destinationHeight;
        const auto iy0 = static_cast<std::uint32_t>(std::floor(sy0));
        const auto iy1 = static_cast<std::uint32_t>(std::ceil(sy1));

        for (std::uint32_t dx = 0; dx < destinationWidth; ++dx) {
            const double sx0 = static_cast<double>(dx) * sourceWidth / destinationWidth;
            const double sx1 = static_cast<double>(dx + 1u) * sourceWidth / destinationWidth;
            const auto ix0 = static_cast<std::uint32_t>(std::floor(sx0));
            const auto ix1 = static_cast<std::uint32_t>(std::ceil(sx1));

            FloatPixel accumulated;
            double totalWeight = 0.0;
            for (std::uint32_t sy = iy0; sy < iy1 && sy < sourceHeight; ++sy) {
                const double wy = std::max(0.0,
                    std::min(sy1, static_cast<double>(sy + 1u)) -
                    std::max(sy0, static_cast<double>(sy)));
                if (wy == 0.0) continue;
                for (std::uint32_t sx = ix0; sx < ix1 && sx < sourceWidth; ++sx) {
                    const double wx = std::max(0.0,
                        std::min(sx1, static_cast<double>(sx + 1u)) -
                        std::max(sx0, static_cast<double>(sx)));
                    const double weight = wx * wy;
                    if (weight == 0.0) continue;

                    const std::size_t srcOffset =
                        (static_cast<std::size_t>(sy) * sourceWidth + sx) * kRgba8BytesPerTexel;
                    const FloatPixel sample = decodeForFiltering(source + srcOffset, format, role);
                    for (int c = 0; c < 4; ++c) {
                        accumulated.c[c] += sample.c[c] * static_cast<float>(weight);
                    }
                    totalWeight += weight;
                }
            }

            if (totalWeight <= 0.0) {
                throw std::runtime_error("texture mip filter produced an empty footprint");
            }
            const float invWeight = static_cast<float>(1.0 / totalWeight);
            for (float& c : accumulated.c) c *= invWeight;

            const std::size_t dstOffset =
                (static_cast<std::size_t>(dy) * destinationWidth + dx) * kRgba8BytesPerTexel;
            encodeFiltered(accumulated, format, role, destination + dstOffset);
        }
    }
}

}  // namespace

TexturePayload TexturePayload::fromDecodedRgba8(
    const DecodedImage& decoded,
    const TextureSource& source,
    TextureNormalEncoding normalEncoding) {
    if (!decoded.pixels || decoded.width == 0 || decoded.height == 0) {
        throw std::invalid_argument("decoded RGBA8 image has no usable pixels");
    }
    if (normalEncoding != TextureNormalEncoding::Direction &&
        normalEncoding != TextureNormalEncoding::Rgba8Mean) {
        throw std::invalid_argument("unknown texture normal encoding");
    }
    if (normalEncoding == TextureNormalEncoding::Rgba8Mean &&
        (source.role != TextureSource::Role::Normal || source.sRGB)) {
        throw std::invalid_argument(
            "mean normal mip encoding requires a linear Normal-role texture source");
    }

    TexturePayload payload;
    payload.m_format = source.sRGB
        ? TexturePayloadFormat::Rgba8Srgb
        : TexturePayloadFormat::Rgba8Unorm;
    payload.m_role = source.role;
    payload.m_width = decoded.width;
    payload.m_height = decoded.height;
    payload.m_sourceDecodeSucceeded = decoded.ok;

    std::uint32_t width = decoded.width;
    std::uint32_t height = decoded.height;
    const bool buildMips = source.mip != TextureSource::MipFilter::Disabled;
    const auto footprint = detail::rgba8MipFootprint(width, height, buildMips);

    if (normalEncoding == TextureNormalEncoding::Rgba8Mean &&
        decoded.ok && buildMips && (width > 1u || height > 1u)) {
        const auto scratchBytes = normalMeanScratchBytes(width, height);
        auto chain = buildNormalMeanMipChain(decoded, footprint.chainBytes, scratchBytes);
        payload.m_normalEncoding = TextureNormalEncoding::Rgba8Mean;
        payload.m_bytes = std::move(chain.pixels);
        payload.m_mips.reserve(chain.layout.levelCount);
        for (std::uint32_t level = 0; level < chain.layout.levelCount; ++level) {
            const auto& slice = chain.layout.levels[level];
            payload.m_mips.push_back(TextureMipSlice{
                .level = level,
                .width = slice.width,
                .height = slice.height,
                .offset = slice.offset,
                .size = slice.bytes,
            });
        }
        const TexturePayloadValidation validation = validateTexturePayload(payload);
        if (!validation.ok) {
            throw std::logic_error("constructed invalid texture payload: " + validation.diagnostic);
        }
        payload.m_contentSha256 = core::sha256Hex(payload.bytes());
        return payload;
    }

    const std::size_t baseBytes = footprint.baseBytes;
    // Avoid a second full-chain allocation while growing the cooked payload.
    payload.m_bytes.reserve(footprint.chainBytes);
    payload.m_mips.reserve(footprint.levels);
    payload.m_bytes.resize(baseBytes);

    if (decoded.ok) {
        std::copy_n(decoded.pixels.get(), baseBytes, payload.m_bytes.data());
    } else {
        const auto fallback = decodeFailurePixel(source.role);
        for (std::size_t offset = 0; offset < baseBytes; offset += kRgba8BytesPerTexel) {
            std::copy(fallback.begin(), fallback.end(), payload.m_bytes.begin() + offset);
        }
    }
    payload.m_mips.push_back(TextureMipSlice{
        .level = 0,
        .width = width,
        .height = height,
        .offset = 0,
        .size = baseBytes,
    });

    while (buildMips && (width > 1 || height > 1)) {
        const std::uint32_t nextWidth = std::max(1u, width / 2u);
        const std::uint32_t nextHeight = std::max(1u, height / 2u);
        const std::size_t nextBytes = checkedRgba8ByteCount(nextWidth, nextHeight);
        const std::size_t nextOffset = payload.m_bytes.size();
        if (nextBytes > std::numeric_limits<std::size_t>::max() - nextOffset) {
            throw std::overflow_error("texture mip chain byte count overflows host size_t");
        }
        payload.m_bytes.resize(nextOffset + nextBytes);

        const auto& previous = payload.m_mips.back();
        downsampleBox(
            payload.m_bytes.data() + previous.offset,
            previous.width,
            previous.height,
            payload.m_bytes.data() + nextOffset,
            nextWidth,
            nextHeight,
            payload.m_format,
            payload.m_role);

        payload.m_mips.push_back(TextureMipSlice{
            .level = static_cast<std::uint32_t>(payload.m_mips.size()),
            .width = nextWidth,
            .height = nextHeight,
            .offset = nextOffset,
            .size = nextBytes,
        });
        width = nextWidth;
        height = nextHeight;
    }

    const TexturePayloadValidation validation = validateTexturePayload(payload);
    if (!validation.ok) {
        throw std::logic_error("constructed invalid texture payload: " + validation.diagnostic);
    }
    payload.m_contentSha256 = core::sha256Hex(payload.bytes());
    return payload;
}

TexturePayload TexturePayload::fromPreparedMipData(
    TexturePayloadFormat format,
    TextureSource::Role role,
    std::uint32_t width,
    std::uint32_t height,
    std::vector<std::uint8_t> bytes,
    std::vector<TextureMipSlice> mips,
    TextureNormalEncoding normalEncoding) {
    TexturePayload payload;
    payload.m_format = format;
    payload.m_role = role;
    payload.m_normalEncoding = normalEncoding;
    payload.m_width = width;
    payload.m_height = height;
    payload.m_sourceDecodeSucceeded = true;
    payload.m_bytes = std::move(bytes);
    payload.m_mips = std::move(mips);

    const auto validation = validateTexturePayload(payload);
    if (!validation.ok) {
        throw std::invalid_argument(
            "invalid prepared texture payload: " + validation.diagnostic);
    }
    payload.m_contentSha256 = core::sha256Hex(payload.bytes());
    return payload;
}

TexturePayloadValidation validateTexturePayload(const TexturePayload& payload) {
    TexturePayloadValidation out;
    if (payload.m_normalEncoding != TextureNormalEncoding::Direction &&
        payload.m_normalEncoding != TextureNormalEncoding::Rgba8Mean) {
        out.diagnostic = "normal encoding is invalid";
        return out;
    }
    if (payload.m_normalEncoding == TextureNormalEncoding::Rgba8Mean &&
        (payload.m_role != TextureSource::Role::Normal ||
         payload.m_format != TexturePayloadFormat::Rgba8Unorm ||
         payload.m_mips.size() <= 1)) {
        out.diagnostic = "mean normal encoding requires a multi-mip linear Rgba8Unorm Normal payload";
        return out;
    }
    if (payload.m_width == 0 || payload.m_height == 0) {
        out.diagnostic = "base extent is zero";
        return out;
    }
    if (payload.m_mips.empty()) {
        out.diagnostic = "mip table is empty";
        return out;
    }
    const auto expectedLevels = fullTextureMipLevels(payload.m_width, payload.m_height);
    if (payload.m_mips.size() != 1 && payload.m_mips.size() != expectedLevels) {
        out.diagnostic = "mip count must be base-only or the complete extent chain";
        return out;
    }
    if (payload.m_bytes.empty()) {
        out.diagnostic = "byte payload is empty";
        return out;
    }

    std::size_t expectedOffset = 0;
    std::uint32_t expectedWidth = payload.m_width;
    std::uint32_t expectedHeight = payload.m_height;
    for (std::size_t i = 0; i < payload.m_mips.size(); ++i) {
        const auto& mip = payload.m_mips[i];
        if (mip.level != static_cast<std::uint32_t>(i) ||
            mip.width != expectedWidth || mip.height != expectedHeight) {
            std::ostringstream message;
            message << "mip " << i << " has inconsistent level or extent";
            out.diagnostic = message.str();
            return out;
        }
        if (mip.offset != expectedOffset) {
            std::ostringstream message;
            message << "mip " << i << " is not contiguous with the previous payload";
            out.diagnostic = message.str();
            return out;
        }

        std::size_t expectedSize = 0;
        try {
            expectedSize = checkedMipByteCount(payload.m_format, mip.width, mip.height);
        } catch (const std::exception& e) {
            out.diagnostic = e.what();
            return out;
        }
        if (mip.offset > payload.m_bytes.size() ||
            mip.size != expectedSize ||
            mip.size > payload.m_bytes.size() - mip.offset) {
            std::ostringstream message;
            message << "mip " << i << " byte range is invalid";
            out.diagnostic = message.str();
            return out;
        }
        expectedOffset += mip.size;
        expectedWidth = std::max(1u, expectedWidth / 2u);
        expectedHeight = std::max(1u, expectedHeight / 2u);
    }

    if (expectedOffset != payload.m_bytes.size()) {
        out.diagnostic = "mip table does not account for the complete byte payload";
        return out;
    }
    if (payload.m_mips.size() > 1 &&
        (payload.m_mips.back().width != 1 || payload.m_mips.back().height != 1)) {
        out.diagnostic = "mip chain does not terminate at 1x1";
        return out;
    }

    out.ok = true;
    return out;
}

const char* texturePayloadFormatName(TexturePayloadFormat format) noexcept {
    switch (format) {
        case TexturePayloadFormat::Rgba8Unorm: return "rgba8-unorm";
        case TexturePayloadFormat::Rgba8Srgb: return "rgba8-srgb";
        case TexturePayloadFormat::Bc5Unorm: return "bc5-unorm";
        case TexturePayloadFormat::Bc7Unorm: return "bc7-unorm";
        case TexturePayloadFormat::Bc7Srgb: return "bc7-srgb";
        case TexturePayloadFormat::Astc4x4Unorm: return "astc-4x4-unorm";
        case TexturePayloadFormat::Astc4x4Srgb: return "astc-4x4-srgb";
        case TexturePayloadFormat::Astc6x6Unorm: return "astc-6x6-unorm";
        case TexturePayloadFormat::Astc6x6Srgb: return "astc-6x6-srgb";
        case TexturePayloadFormat::EacR11G11Unorm: return "eac-r11g11-unorm";
    }
    return "unknown";
}


bool texturePayloadIsSrgb(TexturePayloadFormat format) noexcept {
    switch (format) {
        case TexturePayloadFormat::Rgba8Srgb:
        case TexturePayloadFormat::Bc7Srgb:
        case TexturePayloadFormat::Astc4x4Srgb:
        case TexturePayloadFormat::Astc6x6Srgb:
            return true;
        case TexturePayloadFormat::Rgba8Unorm:
        case TexturePayloadFormat::Bc5Unorm:
        case TexturePayloadFormat::Bc7Unorm:
        case TexturePayloadFormat::Astc4x4Unorm:
        case TexturePayloadFormat::Astc6x6Unorm:
        case TexturePayloadFormat::EacR11G11Unorm:
            return false;
    }
    return false;
}

std::size_t texturePayloadMipByteCount(TexturePayloadFormat format,
                                             std::uint32_t width,
                                             std::uint32_t height) {
    return checkedMipByteCount(format, width, height);
}

bool texturePayloadIsBlockCompressed(TexturePayloadFormat format) noexcept {
    switch (format) {
        case TexturePayloadFormat::Bc5Unorm:
        case TexturePayloadFormat::Bc7Unorm:
        case TexturePayloadFormat::Bc7Srgb:
        case TexturePayloadFormat::Astc4x4Unorm:
        case TexturePayloadFormat::Astc4x4Srgb:
        case TexturePayloadFormat::Astc6x6Unorm:
        case TexturePayloadFormat::Astc6x6Srgb:
        case TexturePayloadFormat::EacR11G11Unorm:
            return true;
        case TexturePayloadFormat::Rgba8Unorm:
        case TexturePayloadFormat::Rgba8Srgb:
            return false;
    }
    return false;
}

}  // namespace mgfx::scene
