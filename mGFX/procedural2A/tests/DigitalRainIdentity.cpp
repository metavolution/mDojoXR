#include "mgfx/procedural2A/DigitalDojo.h"
#include "mgfx/core/Sha256.h"
#include "mgfx/scene/TexturePayload.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <iostream>
#include <limits>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>

namespace {
using namespace mgfx::proc2a;
int checks = 0;
int failures = 0;

void check(bool condition, const char* label) {
    ++checks;
    if (!condition) {
        ++failures;
        std::cerr << "[FAIL] " << label << '\n';
    }
}

Limits limitsForRecipe(const DigitalDojoRecipe& recipe) {
    auto limits = limitsFor(recipe.quality);
    limits.materials = 32; // Counts all resident frames, not just the selected frame.
    return limits;
}

DigitalDojoEnvironment compile(const DigitalDojoRecipe& recipe) {
    auto result = compileDigitalDojo(recipe, limitsForRecipe(recipe));
    if (!result) throw std::runtime_error(result.error().message);
    return std::move(*result);
}

void sameStructure(const DigitalDojoEnvironment& a, const DigitalDojoEnvironment& b);

// Independent byte-level oracle for the default-style recipe. In particular,
// Canonical::text encodes the byte length as little-endian u64 before UTF-8.
std::string expectedReadableRecipeHash(const DigitalDojoRecipe& r) {
    mgfx::core::Sha256 hash;
    const auto u8 = [&](std::uint8_t value) { hash.update(&value, 1); };
    const auto u32 = [&](std::uint32_t value) {
        for (unsigned i = 0; i < 4; ++i) u8(static_cast<std::uint8_t>(value >> (8u * i)));
    };
    const auto u64 = [&](std::uint64_t value) {
        for (unsigned i = 0; i < 8; ++i) u8(static_cast<std::uint8_t>(value >> (8u * i)));
    };
    const auto text = [&](std::string_view value) {
        u64(value.size());
        hash.update(reinterpret_cast<const std::uint8_t*>(value.data()), value.size());
    };
    const auto f32 = [&](float value) { u32(std::bit_cast<std::uint32_t>(value == 0 ? 0.f : value)); };
    const auto f64 = [&](double value) { u64(std::bit_cast<std::uint64_t>(value == 0 ? 0.0 : value)); };
    text("proc2a-digital-dojo-recipe-v2"); u32(1);
    u64(r.masterSeed); u8(static_cast<std::uint8_t>(r.quality)); f32(r.floorY);
    u64(r.rain.masterSeed); u32(r.rain.columns); u32(r.rain.rows); u32(r.rain.cellPixels);
    u32(r.rain.frameCount); f64(r.rain.framesPerSecond); f32(r.rain.density);
    if (r.panelSize) {
        text("code-rain-panel-size-v1"); f32(r.panelSize->width); f32(r.panelSize->height);
    }
    text("viewer-readable-panel-uv-v1");
    constexpr char hex[] = "0123456789abcdef";
    std::string result;
    for (const auto value : hash.finish()) { result.push_back(hex[value >> 4]); result.push_back(hex[value & 15]); }
    return result;
}

void readablePanelUvs() {
    DigitalDojoRecipe recipe;
    recipe.quality = Quality::Low;
    recipe.rain.columns = 2;
    recipe.rain.rows = 12;
    recipe.rain.frameCount = 4;
    for (const bool sized : {false, true}) {
        recipe.panelSize = sized ? std::optional<DigitalDojoPanelSize>{{2.f, 1.5f}} : std::nullopt;
        recipe.readablePanelUvs = false;
        const auto original = compile(recipe);
        recipe.readablePanelUvs = true;
        const auto corrected = compile(recipe);
        check(corrected.report.recipeSha256 == expectedReadableRecipeHash(recipe),
              "readable UV recipe digest has exact independent canonical extension");
        check(corrected.report.recipeSha256 != original.report.recipeSha256 &&
              corrected.report.outputSha256 != original.report.outputSha256,
              "readable UVs have distinct authored and scene identities");
        check(corrected.report.animationSha256 == original.report.animationSha256 &&
              corrected.report.textureSha256 == original.report.textureSha256 &&
              corrected.framesPerSecond == original.framesPerSecond &&
              corrected.codeFrames.size() == original.codeFrames.size(),
              "readable UVs preserve every texture and animation identity");
        check(corrected.report.layoutSha256 == original.report.layoutSha256 &&
              corrected.report.modulesSha256 == original.report.modulesSha256 &&
              corrected.report.budgetSha256 == original.report.budgetSha256,
              "readable UVs preserve layout, modules and budget identity");
        sameStructure(original, corrected);
        for (std::size_t frame = 0; frame < corrected.codeFrames.size(); ++frame) {
            const auto& scene = corrected.codeFrames[frame];
            const auto& before = original.codeFrames[frame];
            const auto& mesh = scene.meshes.front();
            const auto& old = before.meshes.front();
            check(mesh.vertices.size() == 16 && old.vertices.size() == 16 && mesh.indices == old.indices,
                  "all four panels preserve mesh size and winding");
            const auto pixels = scene.textures.front().preparedPayload->bytes();
            const auto oldPixels = before.textures.front().preparedPayload->bytes();
            check(pixels.size() == oldPixels.size() && std::equal(pixels.begin(), pixels.end(), oldPixels.begin()),
                  "each panel frame retains exact texture bytes");
            if (mesh.vertices.size() != 16 || old.vertices.size() != 16) continue;
            for (std::size_t i = 0; i < mesh.vertices.size(); ++i) {
                const auto& v = mesh.vertices[i];
                const auto& prior = old.vertices[i];
                const mgfx::math::vec3 tangent(v.tangent);
                const auto down = glm::cross(v.normal, tangent) * v.tangent.w;
                check(v.position == prior.position && v.normal == prior.normal && v.color == prior.color &&
                      v.uv.x == 1.f - prior.uv.x && v.uv.y == prior.uv.y,
                      "readable UVs flip only U, retaining positions and normals");
                check(tangent == -mgfx::math::vec3(prior.tangent) && v.tangent.w == -prior.tangent.w &&
                      glm::length(down - mgfx::math::vec3(0, -1, 0)) < 1e-6f,
                      "tangent handedness follows U while bitangent remains downward");
            }
            for (std::size_t panel = 0; panel < 4; ++panel) {
                const auto& a = mesh.vertices[panel * 4];
                const auto& b = mesh.vertices[panel * 4 + 1];
                // Looking directly from the room towards the wall: right =
                // view direction cross world up, independently for each side.
                const auto screenRight = glm::cross(-a.normal, mgfx::math::vec3(0, 1, 0));
                const float screenDelta = glm::dot(b.position - a.position, screenRight);
                check(screenDelta * (b.uv.x - a.uv.x) > 0.f,
                      "U increases towards screen right from inside either wall");
            }
        }
        const auto repeated = compile(recipe);
        check(repeated.report.recipeSha256 == corrected.report.recipeSha256 &&
              repeated.report.outputSha256 == corrected.report.outputSha256,
              "readable UV recipe and output are deterministic");
    }
}

void sameStructure(const DigitalDojoEnvironment& a, const DigitalDojoEnvironment& b) {
    check(a.report.layoutSha256 == b.report.layoutSha256, "rain style preserves authored layout");
    check(a.report.uniqueTriangles == b.report.uniqueTriangles &&
          a.report.expandedTriangles == b.report.expandedTriangles &&
          a.report.materials == b.report.materials && a.report.instances == b.report.instances &&
          a.report.textureBytes == b.report.textureBytes,
          "rain style preserves geometry and resident resource counts");
    check(a.architecture.textures.size() == b.architecture.textures.size(), "architecture texture count unchanged");
    for (std::size_t i = 0; i < a.architecture.textures.size() && i < b.architecture.textures.size(); ++i)
        check(a.architecture.textures[i].verifiedContentSha256 == b.architecture.textures[i].verifiedContentSha256,
              "rain style leaves architecture textures unchanged");
}

void legacyIdentity() {
    // Captured using the old identity function and current default rain baker.
    const auto legacy = compile(DigitalDojoRecipe{});
    check(legacy.report.recipeSha256 == "a628cbe61553a636383c894fc4d9c41ba4f69c8b45d68b495e85d3c05be4d146",
          "default recipe retains exact v2 preimage");
    check(legacy.report.outputSha256 == "3dc2b3d37b922af53483007b80eb69ccf6005129e80469c32907f11eab2a84b8",
          "default compiled scene output remains unchanged");
    check(legacy.report.animationSha256 == "ceab14f550c9916c6327acd4216193055f4b01b11e79562169d4c1bf5538d883",
          "default animation identity remains unchanged");
    check(legacy.report.layoutSha256 == "51b8be768c5495bb4ba3a7cb0b9748edb2d38c3c63ff3dfd20d3a4ad875a834a",
          "default layout identity remains unchanged");
}

void physicalPanelSize() {
    DigitalDojoRecipe recipe;
    recipe.quality = Quality::Low;
    recipe.floorY = 1.25f;
    recipe.rain.columns = 2;
    recipe.rain.rows = 12;
    recipe.rain.frameCount = 4;
    recipe.rain.glyphMotion = CodeRainGlyphMotion::FollowStream;
    const auto original = compile(recipe);
    std::set<std::string> identities{original.report.recipeSha256};
    for (const auto size : {DigitalDojoPanelSize{1.f, 2.f},
                            DigitalDojoPanelSize{2.f, 2.f},
                            DigitalDojoPanelSize{1.f, 1.f},
                            DigitalDojoPanelSize{.1f, .1f},
                            DigitalDojoPanelSize{3.2f, 2.4f}}) {
        recipe.panelSize = size;
        const auto sized = compile(recipe);
        const auto repeated = compile(recipe);
        check(identities.insert(sized.report.recipeSha256).second,
              "each authored width and height has distinct recipe identity");
        check(sized.report.recipeSha256 == repeated.report.recipeSha256 &&
              sized.report.outputSha256 == repeated.report.outputSha256,
              "panel size compilation is deterministic");
        check(sized.report.outputSha256 != original.report.outputSha256,
              "physical panel size changes the compiled geometry identity");
        check(sized.report.textureSha256 == original.report.textureSha256 &&
              sized.report.animationSha256 == original.report.animationSha256 &&
              sized.framesPerSecond == original.framesPerSecond &&
              sized.codeFrames.size() == original.codeFrames.size(),
              "physical size leaves texture sequence and caller-time identity unchanged");
        check(sized.report.layoutSha256 == original.report.layoutSha256 &&
              sized.report.modulesSha256 == original.report.modulesSha256 &&
              sized.report.budgetSha256 == original.report.budgetSha256,
              "physical size leaves layout, keepout, modules and budget identities unchanged");
        check(sized.report.uniqueTriangles == original.report.uniqueTriangles &&
              sized.report.expandedTriangles == original.report.expandedTriangles &&
              sized.report.materials == original.report.materials &&
              sized.report.instances == original.report.instances &&
              sized.report.dynamicInstances == original.report.dynamicInstances &&
              sized.report.textureBytes == original.report.textureBytes &&
              sized.report.transientBytes == original.report.transientBytes &&
              sized.report.work == original.report.work,
              "physical size preserves resource counts and charges");
        for (double time : {0., .25, 1., 13.5})
            check(codeRainFrame(time, sized.framesPerSecond, sized.codeFrames.size()) ==
                  codeRainFrame(time, original.framesPerSecond, original.codeFrames.size()),
                  "physical size preserves caller-time frame selection");

        for (std::size_t frame = 0; frame < sized.codeFrames.size(); ++frame) {
            const auto& scene = sized.codeFrames[frame];
            const auto& originalScene = original.codeFrames[frame];
            check(scene.textures.front().verifiedContentSha256 ==
                  originalScene.textures.front().verifiedContentSha256,
                  "each sized frame retains its texture payload identity");
            const auto& mesh = scene.meshes.front();
            const auto& originalMesh = originalScene.meshes.front();
            check(mesh.vertices.size() == 16 && mesh.indices == originalMesh.indices,
                  "sized panels retain four quads and triangle winding");
            if (mesh.vertices.size() != 16 || originalMesh.vertices.size() != 16) continue;
            for (std::size_t i = 0; i < mesh.vertices.size(); ++i) {
                const auto& v = mesh.vertices[i];
                const auto& old = originalMesh.vertices[i];
                const bool left = (i / 4) % 2 == 0;
                const float centreZ = i / 8 == 0 ? -7.25f : 3.25f;
                const float tangent = left ? 1.f : -1.f;
                const float expectedZ = centreZ + tangent * ((v.uv.x - .5f) * size.width);
                const float expectedY = 3.75f + ((3.75f - size.height) - 3.75f) * v.uv.y + recipe.floorY;
                check(std::abs(v.position.x - (left ? -7.36f : 7.36f)) < 1e-5f &&
                      std::abs(v.position.z - expectedZ) < 1e-5f &&
                      std::abs(v.position.y - expectedY) < 1e-5f,
                      "panel coordinates use authored dimensions and floor elevation");
                check(v.uv == old.uv && v.normal == old.normal && v.tangent == old.tangent,
                      "panel size preserves UV orientation and surface frame");
            }
        }
    }

    // Authored intent remains explicit even when requesting the nominal old size.
    recipe.panelSize = DigitalDojoPanelSize{1.3f, 2.35f};
    check(compile(recipe).report.recipeSha256 != original.report.recipeSha256,
          "explicit nominal size has a separate authored identity");

    auto limits = limitsForRecipe(recipe);
    limits.work = limits.transientBytes = limits.textureBytes = 0;
    recipe.panelSize = DigitalDojoPanelSize{};
    const auto emptySize = compileDigitalDojo(recipe, limits);
    check(!emptySize && emptySize.error().code == ErrorCode::InvalidRecipe &&
          emptySize.error().message == "invalid dojo code panel size",
          "default-initialized explicit size rejects before preparation");
    const float infinity = std::numeric_limits<float>::infinity();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    for (const float bad : {0.f, -.1f, std::nextafter(.1f, 0.f), -infinity, infinity, nan}) {
        for (const bool width : {false, true}) {
            recipe.panelSize = width ? DigitalDojoPanelSize{bad, 1.f} : DigitalDojoPanelSize{1.f, bad};
            const auto rejected = compileDigitalDojo(recipe, limits);
            check(!rejected && rejected.error().code == ErrorCode::InvalidRecipe &&
                  rejected.error().message == "invalid dojo code panel size",
                  "invalid panel size rejects before texture and geometry admission");
        }
    }
    for (const auto size : {DigitalDojoPanelSize{std::nextafter(3.2f, infinity), 1.f},
                            DigitalDojoPanelSize{1.f, std::nextafter(2.4f, infinity)}}) {
        recipe.panelSize = size;
        const auto rejected = compileDigitalDojo(recipe, limits);
        check(!rejected && rejected.error().code == ErrorCode::InvalidRecipe &&
              rejected.error().message == "invalid dojo code panel size",
              "panel dimensions above bay bounds reject before preparation");
    }
}

void styledConsumers() {
    DigitalDojoRecipe recipe;
    recipe.quality = Quality::Low;
    recipe.rain.columns = 2;
    recipe.rain.rows = 12;
    recipe.rain.frameCount = 4;
    recipe.rain.density = 1;
    const auto original = compile(recipe);
    std::set<std::string> identities{original.report.recipeSha256};

    for (unsigned style = 0; style < 3; ++style) {
        auto changed = recipe;
        if (style == 0) changed.rain.direction = CodeRainDirection::Up;
        if (style == 1) changed.rain.trailRows = 3;
        if (style == 2) changed.rain.palette = CodeRainPalette{{255, 220, 140}, {255, 120, 20}, {2, 1, 0}};
        const auto world = compile(changed);
        check(identities.insert(world.report.recipeSha256).second, "independent authored styles have distinct recipe identities");
        check(world.report.outputSha256 != original.report.outputSha256, "style reaches compiled panel textures");
        check(world.report.animationSha256 != original.report.animationSha256, "animation identity follows styled sequence");
        check(world.framesPerSecond == original.framesPerSecond, "style does not retune caller-time rate");
        sameStructure(original, world);
        check(compile(changed).report.recipeSha256 == world.report.recipeSha256, "styled recipe identity deterministic");
    }

    auto explicitPalette = recipe;
    explicitPalette.rain.palette = CodeRainPalette{};
    const auto paletteWorld = compile(explicitPalette);
    using ColorField = std::array<std::uint8_t, 3> CodeRainPalette::*;
    for (ColorField field : {&CodeRainPalette::head, &CodeRainPalette::trail, &CodeRainPalette::background}) {
        for (unsigned channel = 0; channel < 3; ++channel) {
            auto changed = explicitPalette;
            ((*changed.rain.palette).*field)[channel] ^= 1u;
            const auto world = compile(changed);
            check(world.report.recipeSha256 != paletteWorld.report.recipeSha256,
                  "every authored RGB component participates in recipe identity");
            check(identities.insert(world.report.recipeSha256).second, "palette roles/channels have distinct canonical positions");
        }
    }

    auto explicitLength = recipe;
    explicitLength.rain.trailRows = 8; // Same pixels as automatic min(rows,8).
    const auto explicitWorld = compile(explicitLength);
    check(explicitWorld.report.recipeSha256 != original.report.recipeSha256,
          "explicit authored length is distinct from automatic intent");
    check(explicitWorld.report.outputSha256 == original.report.outputSha256 &&
          explicitWorld.report.animationSha256 == original.report.animationSha256,
          "equivalent visible content keeps its separate output/animation identities");

    // Invisible styling still changes authored identity; hashing output alone
    // would miss direction and head/trail colors when no columns are active.
    auto dormant = recipe;
    dormant.rain.density = 0;
    const auto dormantOriginal = compile(dormant);
    dormant.rain.direction = CodeRainDirection::Up;
    dormant.rain.palette = CodeRainPalette{}; // Original background unchanged.
    dormant.rain.palette->head = {1, 2, 3};
    const auto dormantStyled = compile(dormant);
    check(dormantStyled.report.recipeSha256 != dormantOriginal.report.recipeSha256,
          "authored identity is independent of visibility");
    check(dormantStyled.report.outputSha256 == dormantOriginal.report.outputSha256 &&
          dormantStyled.report.animationSha256 == dormantOriginal.report.animationSha256,
          "inactive columns do not fabricate different rendered evidence");

    for (const bool invalidDirection : {false, true}) {
        auto invalid = recipe;
        if (invalidDirection) invalid.rain.direction = static_cast<CodeRainDirection>(255);
        else invalid.rain.trailRows = invalid.rain.rows + 1;
        const auto result = compileDigitalDojo(invalid, limitsForRecipe(invalid));
        check(!result && result.error().code == ErrorCode::InvalidRecipe,
              "invalid styles cannot publish a compiled environment or identity");
    }
}

void cadenceIdentity() {
    DigitalDojoRecipe recipe;
    recipe.quality = Quality::Low;
    recipe.rain.columns = 2;
    recipe.rain.rows = 12;
    recipe.rain.frameCount = 24;
    recipe.rain.density = 1;
    const auto original = compile(recipe);
    recipe.rain.cycleMultiplier = 2;
    const auto faster = compile(recipe);
    check(faster.report.recipeSha256 != original.report.recipeSha256,
          "authored cadence participates in recipe identity");
    check(faster.report.outputSha256 != original.report.outputSha256 &&
          faster.report.animationSha256 != original.report.animationSha256,
          "sampled cadence changes compiled rain and animation identity");
    check(faster.framesPerSecond == original.framesPerSecond &&
          faster.codeFrames.size() == original.codeFrames.size(),
          "cadence preserves caller-time rate and flipbook duration");
    sameStructure(original, faster);
    const auto repeated = compile(recipe);
    check(repeated.report.recipeSha256 == faster.report.recipeSha256 &&
          repeated.report.outputSha256 == faster.report.outputSha256,
          "authored cadence compiles deterministically");

    // At two samples per loop, even traversal counts alias to a static image.
    // Preserve distinct authored intent without inventing different pixels.
    recipe.rain.frameCount = 2;
    const auto twice = compile(recipe);
    recipe.rain.cycleMultiplier = 4;
    const auto fourTimes = compile(recipe);
    check(twice.report.recipeSha256 != fourTimes.report.recipeSha256 &&
          twice.report.outputSha256 == fourTimes.report.outputSha256 &&
          twice.report.animationSha256 == fourTimes.report.animationSha256,
          "aliased cadence retains authored identity independently of pixels");

    recipe.rain.density = 0;
    recipe.rain.cycleMultiplier = 1;
    const auto dormant = compile(recipe);
    recipe.rain.cycleMultiplier = 2;
    const auto dormantFaster = compile(recipe);
    check(dormant.report.recipeSha256 != dormantFaster.report.recipeSha256 &&
          dormant.report.outputSha256 == dormantFaster.report.outputSha256 &&
          dormant.report.animationSha256 == dormantFaster.report.animationSha256,
          "invisible cadence changes intent without fabricating output changes");

    auto limits = limitsForRecipe(recipe);
    limits.work = limits.transientBytes = 0;
    for (const auto invalid : {0u, 5u}) {
        recipe.rain.cycleMultiplier = invalid;
        const auto rejected = compileDigitalDojo(recipe, limits);
        check(!rejected && rejected.error().code == ErrorCode::InvalidRecipe,
              "invalid cadence rejects before whole-room preparation");
    }
}

void transportedGlyphIdentity() {
    DigitalDojoRecipe recipe;
    recipe.quality = Quality::Low;
    recipe.rain.columns = 2;
    recipe.rain.rows = 12;
    recipe.rain.frameCount = 24;
    recipe.rain.density = 1;
    const auto fixed = compile(recipe);
    recipe.rain.glyphMotion = CodeRainGlyphMotion::FollowStream;
    const auto moving = compile(recipe);
    check(moving.report.recipeSha256 != fixed.report.recipeSha256,
          "transported glyph intent has its own recipe identity");
    check(moving.report.outputSha256 != fixed.report.outputSha256 &&
          moving.report.animationSha256 != fixed.report.animationSha256,
          "transported glyphs reach compiled textures and animation evidence");
    check(moving.codeFrames.front().textures.front().verifiedContentSha256 ==
          fixed.codeFrames.front().textures.front().verifiedContentSha256,
          "glyph transport begins with the same authored wall cells");
    check(moving.codeFrames.size() == fixed.codeFrames.size() &&
          moving.framesPerSecond == fixed.framesPerSecond,
          "glyph motion preserves caller-time rate and flipbook duration");
    sameStructure(fixed, moving);
    const auto repeated = compile(recipe);
    check(repeated.report.recipeSha256 == moving.report.recipeSha256 &&
          repeated.report.outputSha256 == moving.report.outputSha256,
          "transported glyph compilation is deterministic");

    for (const bool invisible : {false, true}) {
        auto aliased = recipe;
        if (invisible) aliased.rain.density = 0;
        else aliased.rain.rows = 1; // No distinct source row can be transported.
        aliased.rain.glyphMotion = CodeRainGlyphMotion::FixedCells;
        const auto stationary = compile(aliased);
        aliased.rain.glyphMotion = CodeRainGlyphMotion::FollowStream;
        const auto equivalent = compile(aliased);
        check(equivalent.report.recipeSha256 != stationary.report.recipeSha256 &&
              equivalent.report.outputSha256 == stationary.report.outputSha256 &&
              equivalent.report.animationSha256 == stationary.report.animationSha256,
              "invisible or aliased glyph motion changes intent without inventing pixels");
    }

    recipe.rain.glyphMotion = static_cast<CodeRainGlyphMotion>(255);
    auto limits = limitsForRecipe(recipe);
    limits.work = limits.transientBytes = 0;
    const auto invalid = compileDigitalDojo(recipe, limits);
    check(!invalid && invalid.error().code == ErrorCode::InvalidRecipe,
          "invalid glyph motion rejects before any whole-room work");
}

void counterflowIdentity() {
    DigitalDojoRecipe recipe;
    recipe.quality = Quality::Low;
    recipe.rain.columns = 8;
    recipe.rain.rows = 11;
    recipe.rain.frameCount = 12;
    recipe.rain.density = 1;
    recipe.rain.glyphMotion = CodeRainGlyphMotion::FollowStream;
    const auto uniform = compile(recipe);
    std::set<std::string> identities{uniform.report.recipeSha256};
    for (const auto flow : {CodeRainColumnFlow::Alternating, CodeRainColumnFlow::Seeded}) {
        recipe.rain.columnFlow = flow;
        const auto mixed = compile(recipe);
        check(identities.insert(mixed.report.recipeSha256).second,
              "column-flow modes have distinct authored recipe identities");
        check(mixed.report.outputSha256 != uniform.report.outputSha256 &&
              mixed.report.animationSha256 != uniform.report.animationSha256,
              "counterflow reaches compiled panels and animation evidence");
        check(mixed.codeFrames.size() == uniform.codeFrames.size() &&
              mixed.framesPerSecond == uniform.framesPerSecond,
              "counterflow preserves frame count and caller-time rate");
        sameStructure(uniform, mixed);
        const auto repeated = compile(recipe);
        check(repeated.report.recipeSha256 == mixed.report.recipeSha256 &&
              repeated.report.outputSha256 == mixed.report.outputSha256 &&
              repeated.report.animationSha256 == mixed.report.animationSha256,
              "counterflow compilation is deterministic");
    }

    // Preserve authored flow when no visible directional distinction exists.
    for (const bool invisible : {false, true}) {
        auto equivalent = recipe;
        if (invisible) equivalent.rain.density = 0;
        else equivalent.rain.rows = 1;
        equivalent.rain.columnFlow = CodeRainColumnFlow::Uniform;
        const auto original = compile(equivalent);
        for (const auto flow : {CodeRainColumnFlow::Alternating, CodeRainColumnFlow::Seeded}) {
            equivalent.rain.columnFlow = flow;
            const auto mixed = compile(equivalent);
            check(mixed.report.recipeSha256 != original.report.recipeSha256,
                  "invisible or aliased column flow still records authored intent");
            check(mixed.report.outputSha256 == original.report.outputSha256 &&
                  mixed.report.animationSha256 == original.report.animationSha256,
                  "invisible or aliased flow does not invent changed pixels");
            sameStructure(original, mixed);
        }
    }

    auto singleton = recipe;
    singleton.rain.columns = 1;
    singleton.rain.columnFlow = CodeRainColumnFlow::Uniform;
    const auto original = compile(singleton);
    singleton.rain.columnFlow = CodeRainColumnFlow::Alternating;
    const auto alternating = compile(singleton);
    check(alternating.report.recipeSha256 != original.report.recipeSha256 &&
          alternating.report.outputSha256 == original.report.outputSha256,
          "alternating single column keeps base flow but distinct authored intent");

    auto limits = limitsForRecipe(recipe);
    limits.work = limits.transientBytes = 0;
    recipe.rain.columnFlow = static_cast<CodeRainColumnFlow>(255);
    const auto invalid = compileDigitalDojo(recipe, limits);
    check(!invalid && invalid.error().code == ErrorCode::InvalidRecipe,
          "invalid column flow rejects before whole-room preparation");
}

void earlyRainAdmission() {
    DigitalDojoRecipe recipe;
    recipe.quality = Quality::Low;
    recipe.rain.columns = 2;
    recipe.rain.rows = 12;
    recipe.rain.frameCount = 2;
    auto limits = limitsForRecipe(recipe);
    // If geometry preparation runs first, these valid host limits would fail
    // with Budget instead of the actual InvalidRecipe cause being tested.
    limits.work = 0;
    limits.transientBytes = 0;
    for (unsigned field = 0; field < 10; ++field) {
        auto invalid = recipe;
        switch (field) {
        case 0: invalid.rain.columns = 0; break;
        case 1: invalid.rain.rows = 65; break;
        case 2: invalid.rain.cellPixels = 7; break;
        case 3: invalid.rain.frameCount = 65; break;
        case 4: invalid.rain.framesPerSecond = 0; break;
        case 5: invalid.rain.framesPerSecond = std::numeric_limits<double>::infinity(); break;
        case 6: invalid.rain.density = -1; break;
        case 7: invalid.rain.density = std::numeric_limits<float>::quiet_NaN(); break;
        case 8: invalid.rain.trailRows = invalid.rain.rows + 1; break;
        case 9: invalid.rain.direction = static_cast<CodeRainDirection>(255); break;
        }
        const auto rejected = compileDigitalDojo(invalid, limits);
        check(!rejected && rejected.error().code == ErrorCode::InvalidRecipe,
              "rain validation precedes geometry work and allocation admission");
    }
    auto tooWide = recipe;
    tooWide.rain.columns = 64;
    tooWide.rain.cellPixels = 32;
    const auto edge = compileDigitalDojo(tooWide, limits);
    check(!edge && edge.error().code == ErrorCode::Budget &&
          edge.error().message == "code-rain texture edge limit",
          "texture edge rejection also precedes geometry preparation");
    limits.textureBytes = 1;
    const auto resident = compileDigitalDojo(recipe, limits);
    check(!resident && resident.error().code == ErrorCode::Budget &&
          resident.error().message == "code-rain resident texture budget",
          "impossible rain residency rejects before geometry preparation");
}

void aggregateTextureAdmission() {
    DigitalDojoRecipe recipe;
    recipe.quality = Quality::Low;
    recipe.rain.columns = 2;
    recipe.rain.rows = 12;
    recipe.rain.frameCount = 2;
    auto limits = limitsForRecipe(recipe);
    const auto rain = preflightCodeRain(recipe.rain, limits);
    check(bool(rain), "small rain fixture passes independent preflight");
    if (!rain) return;
    // Independently sum the four complete 64x64 RGBA8 architecture mip chains.
    std::uint64_t surfaceBytes = 0;
    for (unsigned edge = 64; edge; edge /= 2)
        surfaceBytes += std::uint64_t(edge) * edge * 4;
    const auto total = 4 * surfaceBytes + rain->textureBytes;
    auto rejectedLimits = limits;
    rejectedLimits.textureBytes = total - 1;
    rejectedLimits.work = 0;
    rejectedLimits.transientBytes = 0;
    check(bool(preflightCodeRain(recipe.rain, rejectedLimits)), "rain alone fits combined-only rejection fixture");
    const auto rejected = compileDigitalDojo(recipe, rejectedLimits);
    check(!rejected && rejected.error().code == ErrorCode::Budget &&
          rejected.error().message == "digital dojo combined resident texture budget",
          "combined one-byte excess rejects before geometry work or allocation");

    auto exactLimits = limits;
    exactLimits.textureBytes = total;
    const auto exact = compileDigitalDojo(recipe, exactLimits);
    const auto generous = compileDigitalDojo(recipe, limits);
    check(bool(exact) && bool(generous), "exact aggregate allowance and generous control compile");
    if (!exact || !generous) return;
    std::uint64_t actualBytes = 0;
    bool allPrepared = true;
    const auto count = [&](const mgfx::scene::Scene& scene) {
        for (const auto& texture : scene.textures) {
            if (!texture.preparedPayload) { allPrepared = false; continue; }
            actualBytes += texture.preparedPayload->bytes().size();
        }
    };
    count(exact->architecture);
    for (const auto& frame : exact->codeFrames) count(frame);
    check(allPrepared && exact->architecture.textures.size() == 4 &&
          exact->codeFrames.size() == recipe.rain.frameCount &&
          actualBytes == total && exact->report.textureBytes == total,
          "actual prepared payload bytes and report match the planned aggregate");
    check(exact->report.outputSha256 == generous->report.outputSha256 &&
          exact->report.animationSha256 == generous->report.animationSha256 &&
          exact->report.textureSha256 == generous->report.textureSha256,
          "exact allowance preserves scene, animation and payload identities");
}
} // namespace

int main() {
    try {
        legacyIdentity();
        physicalPanelSize();
        readablePanelUvs();
        styledConsumers();
        cadenceIdentity();
        transportedGlyphIdentity();
        counterflowIdentity();
        earlyRainAdmission();
        aggregateTextureAdmission();
    } catch (const std::exception& error) {
        check(false, error.what());
    }
    std::cout << "Digital Dojo rain identity: " << checks << " checks, " << failures << " failures\n";
    return failures ? 1 : 0;
}
