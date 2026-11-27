// mgfx/vk/Font.h — TTF → R8 glyph-atlas baking for the text pipeline.
//
// ─── MENTAL MODEL ──────────────────────────────────────────────────────────
// `FontAtlas` is a one-shot bake of ASCII 32..126 from a TTF blob into a
// single R8 atlas image, via stb_truetype's `BakeFontBitmap`. The atlas +
// per-glyph metrics travel together; the engine binds one combined-image
// sampler (set 0 binding 0 in the text pipeline) and issues one instanced
// quad draw per frame for every queued glyph.
//
// Why ASCII only:
//   - keeps the atlas small (95 glyphs at 32 px ≈ 384 KB at 512²)
//   - keeps the codepath simple — no UTF-8 decode, no fallback chains
//   Phase 4+ may extend to a configurable ranges API or a true SDF atlas;
//   for FPS HUDs, version banners, debug strings, ASCII is enough.
//
// Why R8 not RGBA8:
//   - stb_truetype produces grayscale coverage; we treat .r as alpha in
//     the shader and let the per-glyph color come through the per-instance
//     `inInstColor` attribute. R8 is 4× smaller than RGBA8 for the same
//     fidelity and lets us keep the atlas in L1 cache for FPS-counter scale
//     workloads.
//
// Why bake instead of true SDF:
//   - one stbtt_BakeFontBitmap call vs. an SDF generator + multi-channel
//     atlas pipeline. For the demo's 24..32 px HUD-scale output the
//     difference is invisible; the educational value of "atlas of pixel
//     glyphs sampled with bilinear + smoothstep edge AA" outweighs the
//     extra correctness of true SDFs.
//
// References:
//   stb_truetype.h (Sean Barrett, public domain)
//   `text/TextAtlas.cpp` in the older src/rendering codebase (the source
//   we deliberately wrote from scratch here)
// ───────────────────────────────────────────────────────────────────────────
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

#include <vulkan/vulkan.h>

namespace mgfx::vk {

class Context;
class Image;

// Range of ASCII codepoints baked: 32 (' ') through 126 ('~') inclusive.
inline constexpr std::uint32_t kFontFirstChar = 32u;
inline constexpr std::uint32_t kFontNumChars  = 95u;

// Per-glyph metrics, normalized for the engine's text path:
//
//   (u0..u1, v0..v1)  atlas UV rectangle in [0, 1].
//   (xoff, yoff)      pixel offset from the cursor's *baseline* position
//                      to the glyph quad's top-left corner. yoff is
//                      typically negative for above-baseline glyphs (e.g.
//                      'A') and positive for descenders (e.g. 'g').
//   xadvance          cursor advance after this glyph in pixels.
//   (quadW, quadH)    glyph quad pixel size = (x1-x0, y1-y0).
//
// All values are in atlas-baked pixels; the engine scales them by
// `pxSize / pixelHeight()` at draw time.
struct FontGlyph {
    float u0 = 0.0f, v0 = 0.0f, u1 = 0.0f, v1 = 0.0f;
    float xoff = 0.0f, yoff = 0.0f;
    float xadvance = 0.0f;
    float quadW = 0.0f, quadH = 0.0f;
};
static_assert(sizeof(FontGlyph) == 9 * sizeof(float),
              "FontGlyph layout drift — engine packs UV+rect into instance UBO slots by offset");

struct TextHorizontalBounds {
    float left = 0.0f;
    float right = 0.0f;
    bool hasInk = false;
};

// Match TextPass's byte fallback, cursor advance and newline handling. Bounds
// describe emitted glyph quads, including SDF padding and negative bearings.
[[nodiscard]] inline TextHorizontalBounds measureTextHorizontalBounds(
    std::string_view text, std::span<const FontGlyph, kFontNumChars> glyphs) noexcept {
    TextHorizontalBounds bounds{};
    float cursor = 0.0f;
    for (unsigned char c : text) {
        if (c == '\n') { cursor = 0.0f; continue; }
        const auto cp = c >= kFontFirstChar && c < kFontFirstChar + kFontNumChars
            ? static_cast<std::uint32_t>(c) : kFontFirstChar;
        const auto& glyph = glyphs[cp - kFontFirstChar];
        if (glyph.quadW > 0.0f && glyph.quadH > 0.0f) {
            const float left = cursor + glyph.xoff;
            const float right = left + glyph.quadW;
            if (!bounds.hasInk) {
                bounds = {left, right, true};
            } else {
                bounds.left = std::min(bounds.left, left);
                bounds.right = std::max(bounds.right, right);
            }
        }
        cursor += glyph.xadvance;
    }
    return bounds;
}

class FontAtlas {
public:
    // Bake `ttfBytes` at `pixelHeight` into an `atlasSize × atlasSize` R8
    // image. Throws if the atlas can't fit all 95 glyphs at this height —
    // raise `atlasSize` or lower `pixelHeight`. 512 fits 32 px comfortably.
    FontAtlas(Context& ctx,
               std::span<const std::byte> ttfBytes,
               float pixelHeight = 32.0f,
               std::uint32_t atlasSize = 512,
               bool useSdf = true);
    ~FontAtlas();
    FontAtlas(const FontAtlas&)            = delete;
    FontAtlas& operator=(const FontAtlas&) = delete;

    // The R8_UNORM atlas image (LINEAR / CLAMP_TO_EDGE) ready for binding
    // as a combined-image-sampler in the text pipeline's set 0 binding 0.
    const Image& image() const noexcept { return *m_image; }

    std::uint32_t atlasSize()  const noexcept { return m_atlasSize; }
    float         pixelHeight() const noexcept { return m_pixelHeight; }

    // Pixel distance from baseline to the top of the tallest glyph.
    // Approximates the "ascent" line; combine with `lineHeight()` for
    // multi-line layout.
    float ascent()      const noexcept { return m_ascent;     }
    // Vertical line advance (ascent − descent + lineGap) in pixels.
    float lineHeight()  const noexcept { return m_lineHeight; }

    // Glyph metrics for ASCII codepoint `cp` in [32, 127). Out-of-range
    // codepoints fall back to space (a zero-quad / non-zero-advance entry).
    const FontGlyph& glyph(std::uint32_t cp) const noexcept {
        if (cp < kFontFirstChar || cp >= kFontFirstChar + kFontNumChars) {
            cp = ' ';
        }
        return m_glyphs[cp - kFontFirstChar];
    }

    // Width in pixels of `text` rendered at scale = 1.0. Newlines reset
    // the cursor in the engine's `drawText`; here they simply contribute
    // 0 width (use `lineHeight` for vertical advance).
    float measureWidth(std::string_view text) const noexcept;
    [[nodiscard]] TextHorizontalBounds horizontalBounds(std::string_view text) const noexcept {
        return measureTextHorizontalBounds(text, m_glyphs);
    }

private:
    std::unique_ptr<Image>              m_image;
    std::uint32_t                       m_atlasSize   = 0;
    float                               m_pixelHeight = 0.0f;
    float                               m_ascent      = 0.0f;
    float                               m_lineHeight  = 0.0f;
    std::array<FontGlyph, kFontNumChars> m_glyphs{};
};

// Read a TTF file from disk into a heap buffer. Throws on missing or
// unreadable file. Convenience for callers who just want
// `setFont(readTtfFile(path))`.
std::vector<std::byte> readTtfFile(const char* path);

}  // namespace mgfx::vk
