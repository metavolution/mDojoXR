// Font.cpp — atlas baking using stb_truetype.
//
// Single TU defines `STB_TRUETYPE_IMPLEMENTATION` so the header's huge
// implementation body lands in exactly one object file (the canonical
// stb single-header pattern). `STBTT_STATIC` keeps every helper at file
// linkage so a future second TU pulling stb_truetype.h elsewhere won't
// produce duplicate symbols.

// stb_truetype implementation TU. STBTT_STATIC localizes every helper to
// this object file, which is exactly what we want — but combined with
// `-Wunused-function` it produces ~30 warnings for stb helpers we don't
// call from the bake path (PackBegin/End, GetGlyphBitmap, kerning, SVG…).
// They're benign, third-party, and we can't fix them upstream, so silence
// them locally rather than littering the project warning policy.
#if defined(__GNUC__) || defined(__clang__)
#  pragma GCC diagnostic push
#  pragma GCC diagnostic ignored "-Wunused-function"
#endif
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "stb_truetype.h"
#if defined(__GNUC__) || defined(__clang__)
#  pragma GCC diagnostic pop
#endif

#include "mgfx/vk/Font.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Image.h"

#include <fstream>
#include <stdexcept>
#include <string>

namespace mgfx::vk {

namespace {
constexpr std::uint32_t kAtlasMin = 64u;
constexpr std::uint32_t kAtlasMax = 4096u;
}  // namespace

FontAtlas::FontAtlas(Context& ctx,
                      std::span<const std::byte> ttfBytes,
                      float pixelHeight,
                      std::uint32_t atlasSize,
                      bool useSdf)
    : m_atlasSize(atlasSize), m_pixelHeight(pixelHeight) {
    if (ttfBytes.empty()) {
        throw std::invalid_argument("FontAtlas: empty TTF bytes");
    }
    if (atlasSize < kAtlasMin || atlasSize > kAtlasMax) {
        throw std::invalid_argument(
            "FontAtlas: atlasSize must be in [64, 4096]");
    }
    if (pixelHeight <= 0.0f) {
        throw std::invalid_argument(
            "FontAtlas: pixelHeight must be positive");
    }

    const auto* fontData =
        reinterpret_cast<const unsigned char*>(ttfBytes.data());

    std::vector<unsigned char> bitmap(
        static_cast<std::size_t>(atlasSize) * atlasSize, 0);

    // We init fontinfo early since SDF needs it, and v-metrics needs it.
    stbtt_fontinfo info{};
    const int initRc = stbtt_InitFont(&info, fontData, stbtt_GetFontOffsetForIndex(fontData, 0));
    if (!initRc) {
        throw std::runtime_error("FontAtlas: stbtt_InitFont failed");
    }

    if (!useSdf) {
        // ─── Bake R8 atlas (Bitmap path) ───────────────────────────────────
        std::vector<stbtt_bakedchar> baked(kFontNumChars);

        const int bakeRc = stbtt_BakeFontBitmap(
            fontData,
            /*offset=*/0,
            pixelHeight,
            bitmap.data(),
            static_cast<int>(atlasSize),
            static_cast<int>(atlasSize),
            static_cast<int>(kFontFirstChar),
            static_cast<int>(kFontNumChars),
            baked.data());
        if (bakeRc <= 0) {
            throw std::runtime_error(
                "FontAtlas: stbtt_BakeFontBitmap failed — atlas too small for "
                "this pixel height. Raise atlasSize or lower pixelHeight.");
        }

        const float invSize = 1.0f / static_cast<float>(atlasSize);
        for (std::size_t i = 0; i < kFontNumChars; ++i) {
            const auto& b = baked[i];
            FontGlyph& g = m_glyphs[i];
            g.u0       = static_cast<float>(b.x0) * invSize;
            g.v0       = static_cast<float>(b.y0) * invSize;
            g.u1       = static_cast<float>(b.x1) * invSize;
            g.v1       = static_cast<float>(b.y1) * invSize;
            g.xoff     = b.xoff;
            g.yoff     = b.yoff;
            g.xadvance = b.xadvance;
            g.quadW    = static_cast<float>(b.x1 - b.x0);
            g.quadH    = static_cast<float>(b.y1 - b.y0);
        }
    } else {
        // ─── Bake R8 atlas (SDF path) ──────────────────────────────────────
        float scale = stbtt_ScaleForPixelHeight(&info, pixelHeight);
        int padding = 5;
        unsigned char onedge_value = 128;
        float pixel_dist_scale = 25.0f;

        int penX = 1, penY = 1, rowH = 0;
        const float invSize = 1.0f / static_cast<float>(atlasSize);

        for (std::size_t i = 0; i < kFontNumChars; ++i) {
            int cp = kFontFirstChar + i;
            int w = 0, h = 0, xoff = 0, yoff = 0;
            unsigned char* sdf = stbtt_GetCodepointSDF(&info, scale, cp, padding, onedge_value, pixel_dist_scale, &w, &h, &xoff, &yoff);

            int advance = 0, lsb = 0;
            stbtt_GetCodepointHMetrics(&info, cp, &advance, &lsb);

            FontGlyph& g = m_glyphs[i];
            g.xadvance = advance * scale;

            if (sdf && w > 0 && h > 0) {
                if (penX + w + 1 > static_cast<int>(atlasSize)) {
                    penX = 1;
                    penY += rowH + 1;
                    rowH = 0;
                }
                if (penY + h + 1 > static_cast<int>(atlasSize)) {
                    stbtt_FreeSDF(sdf, nullptr);
                    throw std::runtime_error("FontAtlas: SDF atlas too small");
                }

                for (int y = 0; y < h; ++y) {
                    for (int x = 0; x < w; ++x) {
                        bitmap[(penY + y) * atlasSize + (penX + x)] = sdf[y * w + x];
                    }
                }

                g.u0 = penX * invSize;
                g.v0 = penY * invSize;
                g.u1 = (penX + w) * invSize;
                g.v1 = (penY + h) * invSize;
                g.xoff = static_cast<float>(xoff);
                g.yoff = static_cast<float>(yoff);
                g.quadW = static_cast<float>(w);
                g.quadH = static_cast<float>(h);

                penX += w + 1;
                if (h > rowH) rowH = h;

                stbtt_FreeSDF(sdf, nullptr);
            } else {
                if (sdf) stbtt_FreeSDF(sdf, nullptr);
                g.u0 = g.v0 = g.u1 = g.v1 = 0.0f;
                g.xoff = g.yoff = 0.0f;
                g.quadW = g.quadH = 0.0f;
            }
        }
    }

    // ─── Vertical metrics (ascent / descent / lineGap) ────────────────────
    {
        int ascent = 0, descent = 0, lineGap = 0;
        stbtt_GetFontVMetrics(&info, &ascent, &descent, &lineGap);
        const float scale = stbtt_ScaleForPixelHeight(&info, pixelHeight);
        m_ascent     = scale * static_cast<float>(ascent);
        m_lineHeight = scale * static_cast<float>(ascent - descent + lineGap);
    }

    // ─── Upload to a vk::Image ────────────────────────────────────────────
    // R8_UNORM with LINEAR filtering — the smoothstep edge AA in text.frag
    // expects bilinearly-filtered coverage values. CLAMP_TO_EDGE prevents
    // the right/bottom seam from sampling zero outside the populated
    // atlas region.
    Image::CreateInfo ici{};
    ici.width      = atlasSize;
    ici.height     = atlasSize;
    ici.format     = VK_FORMAT_R8_UNORM;
    ici.usage      = VK_IMAGE_USAGE_SAMPLED_BIT
                     | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    ici.aspect     = VK_IMAGE_ASPECT_COLOR_BIT;
    ici.magFilter  = VK_FILTER_LINEAR;
    ici.minFilter  = VK_FILTER_LINEAR;
    ici.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    ici.addressU   = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    ici.addressV   = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    ici.addressW   = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;

    m_image = std::make_unique<Image>(ctx, ici);
    m_image->uploadStaged(bitmap.data(),
                           static_cast<VkDeviceSize>(bitmap.size()));
}

FontAtlas::~FontAtlas() = default;

float FontAtlas::measureWidth(std::string_view text) const noexcept {
    float w = 0.0f;
    for (char c : text) {
        const auto cp = static_cast<std::uint32_t>(
            static_cast<unsigned char>(c));
        if (cp == '\n') continue;
        if (cp < kFontFirstChar) continue;
        w += glyph(cp).xadvance;
    }
    return w;
}

std::vector<std::byte> readTtfFile(const char* path) {
    if (!path) {
        throw std::invalid_argument("readTtfFile: null path");
    }
    std::ifstream f(path, std::ios::ate | std::ios::binary);
    if (!f.is_open()) {
        throw std::runtime_error(
            std::string("readTtfFile: failed to open ") + path);
    }
    const std::streamsize size = f.tellg();
    if (size <= 0) {
        throw std::runtime_error(
            std::string("readTtfFile: empty or unseekable ") + path);
    }
    std::vector<std::byte> bytes(static_cast<std::size_t>(size));
    f.seekg(0);
    f.read(reinterpret_cast<char*>(bytes.data()), size);
    return bytes;
}

}  // namespace mgfx::vk
