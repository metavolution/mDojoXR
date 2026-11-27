#include "mgfx/procedural2A/CodeRain.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <new>
#include <utility>

#include "mgfx/scene/TextureDecode.h"
#include "mgfx/scene/TexturePayload.h"

namespace mgfx::proc2a {
namespace {

// Glyphs are generated from keyed strokes, not borrowed from a typeface.
// A vertical spine and one crossbar ensure that every 5x7 cell has structure;
// the remaining strokes vary independently per seeded source cell.
bool glyphPixel(Id key, unsigned x, unsigned y) noexcept {
    const unsigned spine = 1u + unsigned(key % 3u);
    const unsigned bar = 1u + unsigned((key >> 4u) % 5u);
    const bool vertical = x == spine && y >= 1 && y <= 5;
    const bool horizontal = y == bar && x >= 1 && x <= 3;
    const bool accent = ((key >> (8u + y * 5u + x)) & 1u) != 0;
    return vertical || horizontal || accent;
}

std::uint64_t mipBytes(std::uint32_t width, std::uint32_t height) noexcept {
    std::uint64_t total = 0;
    for (;;) {
        total += std::uint64_t(width) * height * 4;
        if (width == 1 && height == 1) return total;
        width = std::max(1u, width / 2);
        height = std::max(1u, height / 2);
    }
}

} // namespace

std::expected<CodeRainRequirements, Error> preflightCodeRain(
    const CodeRainRecipe& recipe, const Limits& limits) {
    if (recipe.columns < 1 || recipe.columns > 64 ||
        recipe.rows < 1 || recipe.rows > 64 ||
        recipe.cellPixels < 8 || recipe.cellPixels > 32 ||
        recipe.frameCount < 2 || recipe.frameCount > 64 ||
        !std::isfinite(recipe.framesPerSecond) || recipe.framesPerSecond <= 0 ||
        recipe.framesPerSecond > 120 || !std::isfinite(recipe.density) ||
        recipe.density < 0 || recipe.density > 1 || recipe.trailRows > recipe.rows ||
        recipe.cycleMultiplier < 1 || recipe.cycleMultiplier > 4 ||
        (recipe.direction != CodeRainDirection::Down && recipe.direction != CodeRainDirection::Up) ||
        (recipe.glyphMotion != CodeRainGlyphMotion::FixedCells &&
         recipe.glyphMotion != CodeRainGlyphMotion::FollowStream) ||
        (recipe.columnFlow != CodeRainColumnFlow::Uniform &&
         recipe.columnFlow != CodeRainColumnFlow::Alternating &&
         recipe.columnFlow != CodeRainColumnFlow::Seeded))
        return std::unexpected(Error{ErrorCode::InvalidRecipe, "invalid code-rain recipe"});

    const std::uint32_t width = recipe.columns * recipe.cellPixels;
    const std::uint32_t height = recipe.rows * recipe.cellPixels;
    if (width > 512 || height > 512 || width > limits.textureEdge ||
        height > limits.textureEdge)
        return std::unexpected(Error{ErrorCode::Budget, "code-rain texture edge limit"});
    const std::uint64_t frameTextureBytes = mipBytes(width, height);
    const std::uint64_t textureBytes = frameTextureBytes * recipe.frameCount;
    if (textureBytes > limits.textureBytes)
        return std::unexpected(Error{ErrorCode::Budget, "code-rain resident texture budget"});
    return CodeRainRequirements{width, height, frameTextureBytes, textureBytes};
}

std::expected<CodeRainSequence, Error> bakeCodeRain(
    const CodeRainRecipe& recipe, WorkBudget& budget) {
    return bakeCodeRain(recipe, budget, budget.limits.textureBytes);
}

std::expected<CodeRainSequence, Error> bakeCodeRain(
    const CodeRainRecipe& recipe, WorkBudget& budget,
    std::uint64_t availableTextureBytes) {
    try {
        PhaseScope timing(budget, Phase::Surface);
        Limits admissionLimits = budget.limits;
        admissionLimits.textureBytes = std::min(admissionLimits.textureBytes, availableTextureBytes);
        auto requirements = preflightCodeRain(recipe, admissionLimits);
        if (!requirements) return std::unexpected(std::move(requirements.error()));
        const std::uint32_t width = requirements->width;
        const std::uint32_t height = requirements->height;
        const std::uint64_t baseBytes = std::uint64_t(width) * height * 4;

        // Charge before any frame allocation. This includes decode, cumulative
        // mip-vector growth, filtering, hashes, and small per-frame metadata.
        // Fixed extent/count caps above keep all arithmetic safely within uint64.
        const std::uint64_t allocation = recipe.frameCount * (baseBytes * 8 + 4096);
        const std::uint64_t work = recipe.frameCount * (std::uint64_t(width) * height * 8 + 1024);
        budget.spend(work);
        budget.allocate(allocation);

        CodeRainSequence result;
        result.framesPerSecond = recipe.framesPerSecond;
        result.frames.reserve(recipe.frameCount);
        result.textureSha256.reserve(recipe.frameCount);
        const unsigned trailLength = recipe.trailRows == 0
            ? std::min(recipe.rows, 8u) : recipe.trailRows;
        const std::array<std::uint8_t, 3> background = recipe.palette
            ? recipe.palette->background : std::array<std::uint8_t, 3>{1, 5, 3};
        const std::array<std::uint8_t, 3> headColor = recipe.palette
            ? recipe.palette->head : std::array<std::uint8_t, 3>{164, 255, 189};
        struct Column {
            Id key;
            bool active;
            unsigned phase;
            unsigned turns;
            bool down;
        };
        // These keyed properties are independent of both row and frame.
        // Validation above bounds columns to the fixed stack capacity.
        std::array<Column, 64> columns{};
        std::array<unsigned, 64> heads{};
        std::array<unsigned, 64> offsets{};
        budget.spend(0);
        // Pixel-to-glyph coordinates depend only on the validated cell size.
        std::array<unsigned, 32> glyphX{};
        std::array<unsigned, 32> glyphY{};
        for (unsigned px = 1; px + 1 < recipe.cellPixels; ++px)
            glyphX[px] = (px - 1) * 5 / (recipe.cellPixels - 2);
        for (unsigned py = 0; py + 1 < recipe.cellPixels; ++py)
            glyphY[py] = py * 7 / (recipe.cellPixels - 1);
        for (unsigned column = 0; column < recipe.columns; ++column) {
            auto& state = columns[column];
            state.key = seed(recipe.masterSeed, "code-rain-column", column);
            state.active = unit(seed(state.key, "density")) < recipe.density;
            state.phase = unsigned(seed(state.key, "phase") % recipe.rows);
            state.turns = (1u + unsigned(seed(state.key, "speed") % 3u)) * recipe.cycleMultiplier;
            const bool reverse = recipe.columnFlow == CodeRainColumnFlow::Alternating
                ? (column & 1u) != 0
                : recipe.columnFlow == CodeRainColumnFlow::Seeded &&
                    (seed(state.key, "column-flow") & 1u) != 0;
            state.down = (recipe.direction == CodeRainDirection::Down) != reverse;
        }
        for (unsigned frame = 0; frame < recipe.frameCount; ++frame) {
            budget.spend(0); // responsive cancellation between frame bakes
            scene::DecodedImage image;
            image.width = width;
            image.height = height;
            image.ok = true;
            image.pixels = scene::DecodedImage::pixels_type(new std::uint8_t[baseBytes], scene::DecodedImage::Deleter{false});
            for (unsigned column = 0; column < recipe.columns; ++column) {
                const auto& state = columns[column];
                // An integral number of wall heights per sequence makes the
                // transition from the last frame to frame zero continuous.
                const unsigned progress = unsigned(
                    std::uint64_t(frame) * recipe.rows * state.turns / recipe.frameCount);
                offsets[column] = progress % recipe.rows;
                heads[column] = state.down
                    ? (state.phase + progress) % recipe.rows
                    : (state.phase + recipe.rows - offsets[column]) % recipe.rows;
            }
            for (unsigned row = 0; row < recipe.rows; ++row) {
                budget.spend(0);
                for (unsigned column = 0; column < recipe.columns; ++column) {
                    const auto& state = columns[column];
                    const unsigned distance = state.down
                        ? (heads[column] + recipe.rows - row) % recipe.rows
                        : (row + recipe.rows - heads[column]) % recipe.rows;
                    const bool lit = state.active && distance < trailLength;
                    unsigned sourceRow = row;
                    if (recipe.glyphMotion == CodeRainGlyphMotion::FollowStream) {
                        sourceRow = state.down
                            ? (row + recipe.rows - offsets[column]) % recipe.rows
                            : (row + offsets[column]) % recipe.rows;
                    }
                    const Id glyph = lit ? seed(state.key, "glyph", sourceRow) : Id{};
                    // Trail intensity is constant for every glyph pixel in this cell.
                    const unsigned green = lit && distance != 0
                        ? 55 + 155 * (trailLength - distance) / trailLength : 0;
                    std::array<std::uint8_t, 3> glyphColor = headColor;
                    if (lit && distance != 0) {
                        if (recipe.palette) {
                            for (std::size_t channel = 0; channel < glyphColor.size(); ++channel)
                                glyphColor[channel] = static_cast<std::uint8_t>(
                                    unsigned(recipe.palette->trail[channel]) *
                                    (trailLength - distance) / trailLength);
                        } else {
                            glyphColor = {4, static_cast<std::uint8_t>(green),
                                          static_cast<std::uint8_t>(green / 4)};
                        }
                    }
                    for (unsigned py = 0; py < recipe.cellPixels; ++py) {
                        for (unsigned px = 0; px < recipe.cellPixels; ++px) {
                            const auto offset = (std::uint64_t(row * recipe.cellPixels + py) * width +
                                                 column * recipe.cellPixels + px) * 4;
                            auto* pixel = image.pixels.get() + offset;
                            pixel[0] = background[0]; pixel[1] = background[1];
                            pixel[2] = background[2]; pixel[3] = 255;
                            if (!lit || px == 0 || px + 1 == recipe.cellPixels ||
                                py + 1 == recipe.cellPixels) continue;
                            const unsigned gx = glyphX[px];
                            const unsigned gy = glyphY[py];
                            if (!glyphPixel(glyph, gx, gy)) continue;
                            pixel[0] = glyphColor[0]; pixel[1] = glyphColor[1];
                            pixel[2] = glyphColor[2];
                        }
                    }
                }
            }
            scene::TextureSource source;
            source.role = scene::TextureSource::Role::Color;
            source.sRGB = true;
            source.wrapU = source.wrapV = scene::TextureSource::Wrap::ClampToEdge;
            auto payload = scene::TexturePayload::fromDecodedRgba8(image, source);
            if (!scene::validateTexturePayload(payload).ok ||
                payload.bytes().size() != requirements->frameTextureBytes)
                fail(ErrorCode::Geometry, "invalid code-rain mip payload");
            result.textureBytes += payload.bytes().size();
            result.textureSha256.emplace_back(payload.contentSha256());
            source.verifiedContentSha256 = result.textureSha256.back();
            source.preparedPayload = std::make_shared<const scene::TexturePayload>(std::move(payload));
            result.frames.push_back(std::move(source));
        }
        return result;
    } catch (const Failure& failure) {
        return std::unexpected(failure.error);
    } catch (const std::bad_alloc&) {
        return std::unexpected(Error{ErrorCode::Budget, "code-rain allocation failed"});
    }
}

std::size_t codeRainFrame(double seconds, double framesPerSecond, std::size_t frameCount) noexcept {
    if (!std::isfinite(seconds) || seconds < 0 || !std::isfinite(framesPerSecond) ||
        framesPerSecond <= 0 || frameCount == 0) return 0;

    // Split the exponent before multiplication, so even DBL_MAX inputs cannot
    // overflow. Modular doubling keeps the intermediate bounded by frameCount.
    int exponent = 0;
    const double mantissa = std::frexp(framesPerSecond, &exponent);
    const long double modulus = static_cast<long double>(frameCount);
    long double position;
    if (exponent <= 0) {
        position = std::fmod(static_cast<long double>(seconds) * framesPerSecond, modulus);
    } else {
        position = std::fmod(static_cast<long double>(seconds) * mantissa, modulus);
        for (int bit = 0; bit < exponent; ++bit)
            position = std::fmod(position * 2, modulus);
    }
    position = std::floor(position);
    // Guard the conversion even on platforms where long double has the same
    // precision as double and cannot exactly represent SIZE_MAX.
    if (position >= static_cast<long double>(frameCount - 1)) return frameCount - 1;
    return static_cast<std::size_t>(position);
}

} // namespace mgfx::proc2a
