#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <vector>

#include "mgfx/procedural2A/Types.h"
#include "mgfx/scene/Scene.h"

namespace mgfx::proc2a {

enum class CodeRainDirection { Down, Up };
enum class CodeRainGlyphMotion { FixedCells, FollowStream };
enum class CodeRainColumnFlow { Uniform, Alternating, Seeded };

// Display colors are sRGB RGB8; baked textures retain opaque alpha.
struct CodeRainPalette {
    std::array<std::uint8_t, 3> head{164, 255, 189};
    std::array<std::uint8_t, 3> trail{4, 210, 52};
    std::array<std::uint8_t, 3> background{1, 5, 3};
};

// Independent of the frozen procedural-world Recipe and its identities.
struct CodeRainRecipe {
    Id masterSeed = 0x524f4f4d30334dull;
    std::uint32_t columns = 12, rows = 24, cellPixels = 8, frameCount = 24;
    double framesPerSecond = 12;
    float density = .65f;
    CodeRainDirection direction = CodeRainDirection::Down;
    std::uint32_t trailRows = 0; // zero selects the legacy min(rows, 8)
    // No palette uses the original green rendering, including its rounding.
    // An explicit palette fades each trail channel linearly over the resolved trail length.
    std::optional<CodeRainPalette> palette = std::nullopt;
    // Multiplies each column's seeded integer wall-height traversals per loop.
    // Small flipbooks can alias fast motion; FPS and loop duration are unchanged.
    std::uint32_t cycleMultiplier = 1;
    // Opt in to moving the seeded cell glyphs with each column's stream.
    CodeRainGlyphMotion glyphMotion = CodeRainGlyphMotion::FixedCells;
    // Base direction is reversed in odd columns, or where the low bit of
    // seed(columnKey, "column-flow") is set. Uniform preserves legacy output.
    CodeRainColumnFlow columnFlow = CodeRainColumnFlow::Uniform;
};

// Pixel extents and complete RGBA8 mip residency; no native resource ownership.
struct CodeRainRequirements {
    std::uint32_t width, height;
    std::uint64_t frameTextureBytes, textureBytes;
};

// Advisory, allocation-free on success; it reserves no work or allocation budget.
// A result describes only the supplied
// values; the baker validates its actual recipe and limits again before use.
[[nodiscard]] std::expected<CodeRainRequirements, Error> preflightCodeRain(
    const CodeRainRecipe&, const Limits&);

struct CodeRainSequence {
    std::vector<scene::TextureSource> frames;
    double framesPerSecond = 12;
    std::uint64_t textureBytes = 0; // exact sum of all mip payload bytes
    std::vector<std::string> textureSha256;
};

// Cold-path bake. Dimensions: columns/rows 1..64, cellPixels 8..32,
// frameCount 2..64, each texture edge <= min(host textureEdge, 512), density
// 0..1, trailRows 0..rows, cycleMultiplier 1..4, valid direction and glyph
// motion and column-flow values, and finite frame rate > 0 and
// <= 120. The entire sequence must fit
// the supplied remaining work/allocation allowance and textureBytes limit;
// callers sharing a resident-texture budget must subtract existing usage first.
// A full loop consists of frameCount frames, with no duplicated endpoint.
// FollowStream transports glyph rows at the sampled integral column progress;
// fast motion can alias between frames, and integral loops return to frame zero.
// Texel row zero is the top of the wall (v=0); columns proceed left to right
// (u=0 at the left). Callers must preserve that orientation in wall UVs.
[[nodiscard]] std::expected<CodeRainSequence, Error> bakeCodeRain(
    const CodeRainRecipe&, WorkBudget&);

// Caps this rain sequence's residency at the lesser of availableTextureBytes
// and the host limit. The caller owns admission of all other content.
[[nodiscard]] std::expected<CodeRainSequence, Error> bakeCodeRain(
    const CodeRainRecipe&, WorkBudget&, std::uint64_t availableTextureBytes);

// Pure cyclic selection; invalid/negative time, invalid rate, or no frames
// selects frame zero. Does not allocate, including for very large finite time.
[[nodiscard]] std::size_t codeRainFrame(
    double seconds, double framesPerSecond, std::size_t frameCount) noexcept;

} // namespace mgfx::proc2a
