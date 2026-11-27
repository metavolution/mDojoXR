#include "mgfx/procedural2A/CodeRain.h"
#include "mgfx/scene/TexturePayload.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace {
using namespace mgfx::proc2a;
using Color = std::array<std::uint8_t, 3>;
int checks = 0;
int failures = 0;

void check(bool condition, const char* label) {
    ++checks;
    if (!condition) {
        ++failures;
        std::cerr << "[FAIL] " << label << '\n';
    }
}

CodeRainSequence bake(const CodeRainRecipe& recipe) {
    WorkBudget budget;
    auto sequence = bakeCodeRain(recipe, budget);
    if (!sequence) throw std::runtime_error(sequence.error().message);
    return std::move(*sequence);
}

bool cellHas(const CodeRainSequence& sequence, const CodeRainRecipe& recipe,
             unsigned frame, unsigned row, Color color) {
    const auto& payload = *sequence.frames.at(frame).preparedPayload;
    const auto pixels = payload.bytes();
    for (unsigned y = row * recipe.cellPixels; y < (row + 1) * recipe.cellPixels; ++y)
        for (unsigned x = 0; x < recipe.cellPixels; ++x) {
            const auto offset = (std::size_t(y) * payload.width() + x) * 4;
            if (pixels[offset] == color[0] && pixels[offset + 1] == color[1] &&
                pixels[offset + 2] == color[2]) return true;
        }
    return false;
}

bool cellIsBackground(const CodeRainSequence& sequence, const CodeRainRecipe& recipe,
                      unsigned frame, unsigned row, Color color) {
    const auto& payload = *sequence.frames.at(frame).preparedPayload;
    const auto pixels = payload.bytes();
    for (unsigned y = row * recipe.cellPixels; y < (row + 1) * recipe.cellPixels; ++y)
        for (unsigned x = 0; x < recipe.cellPixels; ++x) {
            const auto offset = (std::size_t(y) * payload.width() + x) * 4;
            if (pixels[offset] != color[0] || pixels[offset + 1] != color[1] ||
                pixels[offset + 2] != color[2] || pixels[offset + 3] != 255) return false;
        }
    return true;
}

void legacyOutput() {
    // Captured from the unchanged producer before this opt-in feature was added.
    constexpr std::array<std::string_view, 24> expected{
        "9e159a09f1b3a9531001b1d817ec9ec68d03a8c6707f1e5556f6a9cfe559e134",
        "1c2b33185a188afbc4b138403ec64b84ac679a7ff59d0ab7143fa1ce90673b85",
        "c3457df8d6412965eecd9a271634f2cadbe7be997beeeaa88e8ffc344c52b388",
        "466ae25a8d3807040c8974daf85bebeccf4457483c7e374abede1f5dafa0c052",
        "61705bd7b4cc67aab687b2ad4f58e06663462d2c8eea70171a3fd877afe6ee63",
        "58e4c9af96968e56c598eb1e5bd99e393b27e22ae5523febb56c0f7bbe60edbe",
        "704158aa2be84c06b0b7ca4f6ef95cbf8676895869991a9a3486a73d15437a2f",
        "315cca837dc1ed2cbddee33746c6f076fa6ebb4d3847c784dc89c0b9e29b845e",
        "080a15f9a476b32e0919cefd9412f787e1654301e17d1407857ac53f6271aeb8",
        "e57d704e54f346e6a51293968fa66aaff2001031084c3001237f01a2736ec566",
        "98e18d68be05036d130e67e67c16a88679a0ac278b32ac1cf14cb21e600304ea",
        "b36e06f0e70f3daea478b2138b9ee2d5912c01844249952e6d0ff014330374e1",
        "7709fa269f946e2e9615b4a99a290f143bf1f49c4ec3e476c7229b6b47da8671",
        "95f90f33ae56d737cc1c7f48385cb17e6fbecb724a2d3374d0d6b50c5105186a",
        "16dedd5e8ac2abccc300aefe56163725c81a35e67c113f4c695327f8c6205f0c",
        "5de1a99b93790783d4dd6d2e12b88d2236ee3a10d09dcba80133e5695c876134",
        "83fd0e9202f83aa035ebb8a0cbc1c7410ab484d19b6d9dbddc9a53ee988cf72a",
        "95134a89acfe355f901e149d8b1482f37b8c6645d02d3dae1566b5c3980f0651",
        "cb6e0019f40c8fe8eedc8a6355c63fb76585864144019fe5f5fd7784e1fe4cd2",
        "acd193b4bf320e0ff7c211436175aa04f78e54e868dec5e86fbda01ed210de6c",
        "67d67e1b526dba4f8029d04043cd9869bc68bee2b99b8d0e4e820492673e7b65",
        "3bdff33dc56ae98cdab5ca5ce402f3d6f475744309f80c86eb7fa082d112b655",
        "0a75f84c25c8f97e2d6089008b189b302b2c82394c0cc91360ba868e137613e1",
        "bc0d8e9c1a550b1f54f0d9e85d6d0bbbbd0ec5b0aaa6408dc913c373d2c2628a",
    };
    const auto sequence = bake(CodeRainRecipe{});
    check(sequence.textureBytes == 2359104, "default resident bytes remain exact");
    check(sequence.textureSha256.size() == expected.size(), "default frame count unchanged");
    if (sequence.textureSha256.size() != expected.size()) return;
    for (std::size_t frame = 0; frame < expected.size(); ++frame)
        check(sequence.textureSha256[frame] == expected[frame], "all default mip payloads remain byte-identical");
}

void directionAndPalette() {
    CodeRainRecipe recipe;
    recipe.columns = 1;
    recipe.rows = 16;
    recipe.cellPixels = 8;
    recipe.frameCount = 16;
    recipe.framesPerSecond = 16; // Exact one-second cycle for the selection boundary check.
    recipe.density = 1;
    recipe.trailRows = 4;
    recipe.palette = CodeRainPalette{{250, 100, 70}, {80, 160, 240}, {1, 2, 3}};
    const auto columnKey = seed(recipe.masterSeed, "code-rain-column", 0);
    const unsigned phase = unsigned(seed(columnKey, "phase") % recipe.rows);
    const unsigned speed = 1u + unsigned(seed(columnKey, "speed") % 3u);
    const auto down = bake(recipe);
    check(bake(recipe).textureSha256 == down.textureSha256, "custom bake deterministic");
    recipe.direction = CodeRainDirection::Up;
    const auto up = bake(recipe);
    check(up.textureSha256 != down.textureSha256, "upward flow has distinct output identity");
    check(up.textureBytes == down.textureBytes, "direction does not grow residency");
    check(codeRainFrame(16.0 / recipe.framesPerSecond, recipe.framesPerSecond, recipe.frameCount) == 0,
          "caller-time selection wraps without duplicated endpoint");
    for (const auto direction : {CodeRainDirection::Down, CodeRainDirection::Up}) {
        const auto& sequence = direction == CodeRainDirection::Down ? down : up;
        for (unsigned frame = 0; frame < recipe.frameCount; ++frame) {
            const auto travel = frame * speed % recipe.rows;
            const auto head = direction == CodeRainDirection::Down
                ? (phase + travel) % recipe.rows : (phase + recipe.rows - travel) % recipe.rows;
            const auto tail = [&](unsigned distance) {
                return direction == CodeRainDirection::Down
                    ? (head + recipe.rows - distance) % recipe.rows : (head + distance) % recipe.rows;
            };
            check(cellHas(sequence, recipe, frame, head, recipe.palette->head), "head follows selected direction");
            check(cellHas(sequence, recipe, frame, tail(1), Color{60, 120, 180}), "near trail fades authored RGB");
            check(cellHas(sequence, recipe, frame, tail(3), Color{20, 40, 60}), "far trail fades authored RGB");
            check(cellIsBackground(sequence, recipe, frame, tail(4), recipe.palette->background),
                  "trail length ends at its declared row boundary");
            unsigned lit = 0;
            for (unsigned row = 0; row < recipe.rows; ++row)
                lit += !cellIsBackground(sequence, recipe, frame, row, recipe.palette->background);
            check(lit == recipe.trailRows, "exactly the authored number of cells are lit");
        }
    }
    recipe.trailRows = 1;
    const auto headOnly = bake(recipe);
    for (unsigned row = 0; row < recipe.rows; ++row)
        check(row == phase || cellIsBackground(headOnly, recipe, 0, row, recipe.palette->background),
              "one-row trail emits only the head");
}

void variablePanelAndBounds() {
    CodeRainRecipe recipe;
    recipe.columns = 3;
    recipe.rows = 7;
    recipe.frameCount = 2;
    recipe.direction = CodeRainDirection::Up;
    recipe.trailRows = recipe.rows;
    recipe.palette = CodeRainPalette{{255, 210, 100}, {255, 120, 20}, {2, 1, 0}};
    auto sequence = bake(recipe);
    check(sequence.frames.front().preparedPayload->width() == 24 &&
          sequence.frames.front().preparedPayload->height() == 56,
          "non-square panel grid retains explicit pixel dimensions");
    recipe.density = 0;
    const auto empty = bake(recipe);
    const auto bytes = empty.frames.front().preparedPayload->bytes();
    for (std::size_t offset = 0; offset < 24u * 56u * 4u; offset += 4)
        if (bytes[offset] != 2 || bytes[offset + 1] != 1 || bytes[offset + 2] != 0 || bytes[offset + 3] != 255) {
            check(false, "density zero keeps authored background and opaque alpha");
            return;
        }
    check(true, "density zero keeps authored background and opaque alpha");

    for (const bool badDirection : {false, true}) {
        auto invalid = recipe;
        if (badDirection) invalid.direction = static_cast<CodeRainDirection>(255);
        else invalid.trailRows = recipe.rows + 1;
        WorkBudget budget;
        const auto rejected = bakeCodeRain(invalid, budget);
        check(!rejected && rejected.error().code == ErrorCode::InvalidRecipe,
              "invalid direction or oversized trail rejects");
        check(budget.work == 0 && budget.allocationBytes == 0, "invalid styles reject before work/allocation");
    }
    WorkBudget budget;
    budget.limits.textureBytes = 1;
    const auto rejected = bakeCodeRain(recipe, budget);
    check(!rejected && rejected.error().code == ErrorCode::Budget,
          "custom style retains resident texture budget admission");
    check(budget.allocationBytes == 0, "resident budget rejection allocates nothing");
    bool cancelled = true;
    WorkBudget cancelledBudget;
    cancelledBudget.cancelled = &cancelled;
    const auto stopped = bakeCodeRain(recipe, cancelledBudget);
    check(!stopped && stopped.error().code == ErrorCode::Cancelled,
          "custom style preserves cooperative cancellation");
}

void authoredCadence() {
    CodeRainRecipe recipe;
    recipe.columns = 1;
    recipe.rows = 32;
    recipe.frameCount = 32;
    recipe.framesPerSecond = 32;
    recipe.density = 1;
    recipe.trailRows = 1;
    recipe.palette = CodeRainPalette{{250, 100, 70}, {80, 160, 240}, {1, 2, 3}};
    WorkBudget legacyBudget;
    const auto legacy = bakeCodeRain(recipe, legacyBudget);
    recipe.cycleMultiplier = 2;
    WorkBudget fasterBudget;
    const auto faster = bakeCodeRain(recipe, fasterBudget);
    check(bool(legacy) && bool(faster), "default and authored cadence bake");
    if (!legacy || !faster) return;
    check(faster->textureSha256 == bake(recipe).textureSha256,
          "authored cadence is deterministic");
    check(faster->textureSha256 != legacy->textureSha256,
          "authored cadence changes this visible multi-frame sequence");
    check(faster->textureBytes == legacy->textureBytes &&
          faster->frames.size() == legacy->frames.size() &&
          faster->framesPerSecond == legacy->framesPerSecond &&
          fasterBudget.work == legacyBudget.work &&
          fasterBudget.allocationBytes == legacyBudget.allocationBytes &&
          faster->frames.front().preparedPayload->width() == legacy->frames.front().preparedPayload->width() &&
          faster->frames.front().preparedPayload->height() == legacy->frames.front().preparedPayload->height(),
          "cadence preserves dimensions, duration and resource charges");

    const auto columnKey = seed(recipe.masterSeed, "code-rain-column", 0);
    const unsigned phase = unsigned(seed(columnKey, "phase") % recipe.rows);
    const unsigned turns = (1u + unsigned(seed(columnKey, "speed") % 3u)) * recipe.cycleMultiplier;
    for (const auto direction : {CodeRainDirection::Down, CodeRainDirection::Up}) {
        recipe.direction = direction;
        const auto sequence = direction == CodeRainDirection::Down ? *faster : bake(recipe);
        for (unsigned frame = 0; frame < recipe.frameCount; ++frame) {
            const unsigned progress = frame * recipe.rows * turns / recipe.frameCount;
            const unsigned head = direction == CodeRainDirection::Down
                ? (phase + progress) % recipe.rows
                : (phase + recipe.rows - progress % recipe.rows) % recipe.rows;
            check(cellHas(sequence, recipe, frame, head, recipe.palette->head),
                  "head follows seeded multiplied turns at each sampled frame");
        }
        check(codeRainFrame(1.0 - 1.0 / recipe.framesPerSecond, recipe.framesPerSecond, recipe.frameCount) == 31 &&
              codeRainFrame(1.0, recipe.framesPerSecond, recipe.frameCount) == 0 &&
              (recipe.frameCount * recipe.rows * turns / recipe.frameCount) % recipe.rows == 0,
              "finite loop returns to its starting phase at the next frame boundary");
    }
    recipe.cycleMultiplier = 4;
    check(bool(preflightCodeRain(recipe, Limits{})), "maximum cadence is admitted");
    for (unsigned invalid : {0u, 5u}) {
        recipe.cycleMultiplier = invalid;
        WorkBudget budget;
        const auto rejected = bakeCodeRain(recipe, budget);
        check(!rejected && rejected.error().code == ErrorCode::InvalidRecipe &&
              budget.work == 0 && budget.allocationBytes == 0,
              "cadence outside 1..4 rejects before work or allocation");
    }
}

bool sameGlyphMask(const CodeRainSequence& sequence, const CodeRainRecipe& recipe,
                   unsigned frame, unsigned row, unsigned sourceRow, unsigned column) {
    const auto& target = *sequence.frames.at(frame).preparedPayload;
    const auto& initial = *sequence.frames.front().preparedPayload;
    const auto targetBytes = target.bytes();
    const auto initialBytes = initial.bytes();
    const auto background = recipe.palette->background;
    for (unsigned y = 0; y < recipe.cellPixels; ++y) {
        for (unsigned x = 0; x < recipe.cellPixels; ++x) {
            const auto targetOffset = (std::size_t(row * recipe.cellPixels + y) * target.width() +
                                       column * recipe.cellPixels + x) * 4;
            const auto initialOffset = (std::size_t(sourceRow * recipe.cellPixels + y) * initial.width() +
                                        column * recipe.cellPixels + x) * 4;
            const auto lit = [&](const auto& pixels, std::size_t offset) {
                return pixels[offset] != background[0] || pixels[offset + 1] != background[1] ||
                       pixels[offset + 2] != background[2];
            };
            if (lit(targetBytes, targetOffset) != lit(initialBytes, initialOffset)) return false;
        }
    }
    return true;
}

void glyphMotion() {
    CodeRainRecipe recipe;
    recipe.columns = 3;
    recipe.rows = 16;
    recipe.frameCount = 16;
    recipe.framesPerSecond = 16;
    recipe.density = 1;
    recipe.trailRows = recipe.rows; // Every source glyph is visible at frame zero.
    recipe.palette = CodeRainPalette{{250, 100, 70}, {80, 160, 240}, {1, 2, 3}};
    for (const auto direction : {CodeRainDirection::Down, CodeRainDirection::Up}) {
        for (const unsigned multiplier : {1u, 2u}) {
            recipe.direction = direction;
            recipe.cycleMultiplier = multiplier;
            recipe.glyphMotion = CodeRainGlyphMotion::FixedCells;
            WorkBudget fixedBudget;
            const auto fixed = bakeCodeRain(recipe, fixedBudget);
            recipe.glyphMotion = CodeRainGlyphMotion::FollowStream;
            WorkBudget streamBudget;
            const auto stream = bakeCodeRain(recipe, streamBudget);
            check(bool(fixed) && bool(stream), "fixed and stream glyph fixtures bake");
            if (!fixed || !stream) return;
            check(stream->textureSha256.front() == fixed->textureSha256.front(),
                  "stream motion starts with exactly the fixed frame zero");
            check(stream->textureSha256 == bake(recipe).textureSha256,
                  "stream glyph motion is deterministic");
            check(stream->textureSha256 != fixed->textureSha256,
                  "visible stream glyph motion changes actual baked output");
            check(stream->textureBytes == fixed->textureBytes &&
                  stream->frames.size() == fixed->frames.size() &&
                  stream->framesPerSecond == fixed->framesPerSecond &&
                  streamBudget.work == fixedBudget.work &&
                  streamBudget.allocationBytes == fixedBudget.allocationBytes &&
                  stream->frames.front().preparedPayload->width() == fixed->frames.front().preparedPayload->width() &&
                  stream->frames.front().preparedPayload->height() == fixed->frames.front().preparedPayload->height(),
                  "glyph motion preserves dimensions, timing and resource charges");
            for (unsigned column = 0; column < recipe.columns; ++column) {
                const auto key = seed(recipe.masterSeed, "code-rain-column", column);
                const unsigned phase = unsigned(seed(key, "phase") % recipe.rows);
                const unsigned turns = (1u + unsigned(seed(key, "speed") % 3u)) * multiplier;
                for (unsigned frame = 0; frame < recipe.frameCount; ++frame) {
                    const unsigned progress = frame * recipe.rows * turns / recipe.frameCount;
                    if (column == 0) {
                        const unsigned head = direction == CodeRainDirection::Down
                            ? (phase + progress) % recipe.rows
                            : (phase + recipe.rows - progress % recipe.rows) % recipe.rows;
                        const unsigned nearTrail = direction == CodeRainDirection::Down
                            ? (head + recipe.rows - 1) % recipe.rows : (head + 1) % recipe.rows;
                        check(cellHas(*stream, recipe, frame, head, recipe.palette->head) &&
                              cellHas(*stream, recipe, frame, nearTrail, Color{75, 150, 225}),
                              "stream preserves head position and trail color");
                    }
                    for (unsigned row = 0; row < recipe.rows; ++row) {
                        const unsigned sourceRow = direction == CodeRainDirection::Down
                            ? (row + recipe.rows - progress % recipe.rows) % recipe.rows
                            : (row + progress) % recipe.rows;
                        check(sameGlyphMask(*stream, recipe, frame, row, sourceRow, column),
                              "stream transports frame-zero glyph masks by seeded column progress");
                    }
                }
                check((recipe.frameCount * recipe.rows * turns / recipe.frameCount) % recipe.rows == 0,
                      "whole-number column turns return glyphs to their source rows");
            }
            check(codeRainFrame(double(recipe.frameCount) / recipe.framesPerSecond,
                                recipe.framesPerSecond, recipe.frameCount) == 0,
                  "stream playback returns to frame zero at the loop boundary");
        }
    }
    for (const int invalid : {-1, 2, 255}) {
        recipe.glyphMotion = static_cast<CodeRainGlyphMotion>(invalid);
        WorkBudget budget;
        const auto preflight = preflightCodeRain(recipe, budget.limits);
        const auto rejected = bakeCodeRain(recipe, budget);
        check(!preflight && preflight.error().code == ErrorCode::InvalidRecipe &&
              !rejected && rejected.error().code == ErrorCode::InvalidRecipe &&
              budget.work == 0 && budget.allocationBytes == 0,
              "invalid glyph motion rejects in preflight before work or allocation");
    }
}

// Compare only base-level pixels: mip filters may cross a panel's right edge
// and legitimately differ when a longer panel has additional neighbours.
bool sameColumnPixels(const CodeRainSequence& a, const CodeRainSequence& b,
                      const CodeRainRecipe& recipe, unsigned column) {
    if (a.frames.size() != b.frames.size()) return false;
    for (std::size_t frame = 0; frame < a.frames.size(); ++frame) {
        const auto& left = *a.frames[frame].preparedPayload;
        const auto& right = *b.frames[frame].preparedPayload;
        if (left.height() != right.height()) return false;
        const auto lp = left.bytes();
        const auto rp = right.bytes();
        for (unsigned y = 0; y < left.height(); ++y)
            for (unsigned x = column * recipe.cellPixels; x < (column + 1) * recipe.cellPixels; ++x)
                for (unsigned channel = 0; channel < 4; ++channel)
                    if (lp[(std::size_t(y) * left.width() + x) * 4 + channel] !=
                        rp[(std::size_t(y) * right.width() + x) * 4 + channel]) return false;
    }
    return true;
}

void columnFlow() {
    CodeRainRecipe recipe;
    recipe.columns = 12;
    recipe.rows = 8;
    recipe.frameCount = 8;
    recipe.density = 1;
    recipe.trailRows = 4;
    recipe.cycleMultiplier = 1;
    recipe.palette = CodeRainPalette{{250, 100, 70}, {80, 160, 240}, {1, 2, 3}};
    // Choose a deterministic bounded fixture with both seeded directions.
    bool diverse = false;
    for (Id candidate = 0; candidate < 128 && !diverse; ++candidate) {
        unsigned reversed = 0;
        for (unsigned column = 0; column < recipe.columns; ++column) {
            const auto key = seed(candidate, "code-rain-column", column);
            reversed += (seed(key, "column-flow") & 1u) != 0;
        }
        if (reversed > 0 && reversed < recipe.columns) {
            recipe.masterSeed = candidate;
            diverse = true;
        }
    }
    check(diverse, "bounded fixture has both seeded directions");
    if (!diverse) return;

    for (const auto glyph : {CodeRainGlyphMotion::FixedCells, CodeRainGlyphMotion::FollowStream}) {
        recipe.glyphMotion = glyph;
        recipe.columnFlow = CodeRainColumnFlow::Uniform;
        recipe.direction = CodeRainDirection::Down;
        WorkBudget downBudget;
        auto down = bakeCodeRain(recipe, downBudget);
        recipe.direction = CodeRainDirection::Up;
        auto up = bake(recipe);
        check(bool(down), "uniform direction reference bakes");
        if (!down) return;
        unsigned distinguishable = 0;
        for (unsigned column = 0; column < recipe.columns; ++column)
            distinguishable += !sameColumnPixels(*down, up, recipe, column);
        check(distinguishable == recipe.columns, "each reference column distinguishes directions");

        for (const auto base : {CodeRainDirection::Down, CodeRainDirection::Up}) {
            for (const auto flow : {CodeRainColumnFlow::Alternating, CodeRainColumnFlow::Seeded}) {
                recipe.direction = base;
                recipe.columnFlow = flow;
                WorkBudget mixedBudget;
                const auto mixed = bakeCodeRain(recipe, mixedBudget);
                check(bool(mixed), "mixed column fixture bakes");
                if (!mixed) return;
                check(mixed->textureSha256 == bake(recipe).textureSha256,
                      "mixed columns are deterministic");
                check(mixed->textureBytes == down->textureBytes &&
                      mixed->frames.size() == down->frames.size() &&
                      mixed->framesPerSecond == down->framesPerSecond &&
                      mixedBudget.work == downBudget.work &&
                      mixedBudget.allocationBytes == downBudget.allocationBytes,
                      "column flow preserves timing, residency and budget charges");
                unsigned reversed = 0;
                for (unsigned column = 0; column < recipe.columns; ++column) {
                    const auto key = seed(recipe.masterSeed, "code-rain-column", column);
                    const bool reverse = flow == CodeRainColumnFlow::Alternating
                        ? (column & 1u) != 0 : (seed(key, "column-flow") & 1u) != 0;
                    reversed += reverse;
                    const bool expectedDown = (base == CodeRainDirection::Down) != reverse;
                    check(sameColumnPixels(*mixed, expectedDown ? *down : up, recipe, column),
                          "mixed column pixels match the selected uniform reference");
                }
                check(reversed > 0 && reversed < recipe.columns,
                      "fixture exercises both base and reversed directions");

                auto prefixRecipe = recipe;
                prefixRecipe.columns = 5;
                const auto prefix = bake(prefixRecipe);
                for (unsigned column = 0; column < prefixRecipe.columns; ++column)
                    check(sameColumnPixels(*mixed, prefix, prefixRecipe, column),
                          "existing columns retain base pixels when panel grows");
            }
        }
    }
    for (const int invalid : {-1, 3, 255}) {
        recipe.columnFlow = static_cast<CodeRainColumnFlow>(invalid);
        WorkBudget budget;
        const auto preflight = preflightCodeRain(recipe, budget.limits);
        const auto rejected = bakeCodeRain(recipe, budget);
        check(!preflight && preflight.error().code == ErrorCode::InvalidRecipe &&
              !rejected && rejected.error().code == ErrorCode::InvalidRecipe &&
              budget.work == 0 && budget.allocationBytes == 0,
              "invalid column flow rejects before work or allocation");
    }
}

void preflightRequirements() {
    CodeRainRecipe recipe;
    recipe.columns = 3;
    recipe.rows = 7;
    recipe.frameCount = 2;
    WorkBudget budget;
    // Complete NPOT RGBA8 mip chain: 24x56,12x28,6x14,3x7,1x3,1x1.
    constexpr std::uint64_t frameBytes = 7156;
    budget.limits.textureBytes = frameBytes * 2;
    const auto admitted = preflightCodeRain(recipe, budget.limits);
    check(admitted && admitted->width == 24 && admitted->height == 56 &&
          admitted->frameTextureBytes == frameBytes && admitted->textureBytes == frameBytes * 2,
          "preflight reports exact NPOT dimensions and complete resident mip bytes");
    if (!admitted) return;
    check(budget.work == 0 && budget.allocationBytes == 0, "preflight does not consume the execution budget");
    const auto baked = bakeCodeRain(recipe, budget);
    check(baked && baked->textureBytes == admitted->textureBytes,
          "baker and preflight share one exact texture footprint");

    --budget.limits.textureBytes;
    const auto overBudget = preflightCodeRain(recipe, budget.limits);
    check(!overBudget && overBudget.error().code == ErrorCode::Budget,
          "one byte below complete sequence residency rejects in preflight");

    // An earlier advisory result does not authorize a later mutated request.
    recipe.direction = static_cast<CodeRainDirection>(255);
    WorkBudget fresh;
    const auto rejected = bakeCodeRain(recipe, fresh);
    check(!rejected && rejected.error().code == ErrorCode::InvalidRecipe &&
          fresh.work == 0 && fresh.allocationBytes == 0,
          "baker revalidates current recipe before allocating or charging work");
}

bool sameLimits(const Limits& a, const Limits& b) {
    return a.uniqueTriangles == b.uniqueTriangles && a.expandedTriangles == b.expandedTriangles &&
           a.instances == b.instances && a.materials == b.materials &&
           a.textureBytes == b.textureBytes && a.transientBytes == b.transientBytes &&
           a.nodes == b.nodes && a.edges == b.edges && a.work == b.work &&
           a.textureEdge == b.textureEdge && a.animationChannels == b.animationChannels &&
           a.dynamicInstances == b.dynamicInstances && a.drawCommands == b.drawCommands;
}

void cappedResidency() {
    CodeRainRecipe recipe;
    recipe.columns = 3;
    recipe.rows = 7;
    recipe.frameCount = 2;
    WorkBudget baselineBudget;
    const auto requirements = preflightCodeRain(recipe, baselineBudget.limits);
    check(bool(requirements), "capped rain fixture passes preflight");
    if (!requirements) return;
    const auto baseline = bakeCodeRain(recipe, baselineBudget);
    WorkBudget exactBudget;
    const auto originalLimits = exactBudget.limits;
    const auto exact = bakeCodeRain(recipe, exactBudget, requirements->textureBytes);
    check(baseline && exact && exact->textureBytes == requirements->textureBytes &&
          exact->textureSha256 == baseline->textureSha256,
          "exact child allowance preserves legacy payload identities and byte count");
    check(sameLimits(exactBudget.limits, originalLimits), "successful capped bake preserves host limits");

    WorkBudget underBudget;
    const auto underLimits = underBudget.limits;
    const auto under = bakeCodeRain(recipe, underBudget, requirements->textureBytes - 1);
    check(!under && under.error().code == ErrorCode::Budget &&
          underBudget.work == 0 && underBudget.allocationBytes == 0,
          "child allowance one byte short rejects before work and allocation");
    check(sameLimits(underBudget.limits, underLimits), "rejected child allowance preserves host limits");

    WorkBudget parentBudget;
    parentBudget.limits.textureBytes = requirements->textureBytes - 1;
    const auto parentLimits = parentBudget.limits;
    const auto parentRejected = bakeCodeRain(recipe, parentBudget, requirements->textureBytes);
    check(!parentRejected && parentRejected.error().code == ErrorCode::Budget &&
          parentBudget.work == 0 && parentBudget.allocationBytes == 0,
          "larger child allowance cannot widen the host limit");
    check(sameLimits(parentBudget.limits, parentLimits), "host-limit rejection preserves host limits");
}
} // namespace

int main() {
    try {
        legacyOutput();
        directionAndPalette();
        variablePanelAndBounds();
        authoredCadence();
        glyphMotion();
        columnFlow();
        preflightRequirements();
        cappedResidency();
    } catch (const std::exception& error) {
        check(false, error.what());
    }
    std::cout << "Code-rain styles: " << checks << " checks, " << failures << " failures\n";
    return failures ? 1 : 0;
}
