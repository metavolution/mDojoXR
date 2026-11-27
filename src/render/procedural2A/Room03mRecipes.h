#pragma once
#include "app/Room03mSelection.h"
#include "mgfx/procedural2A/DigitalDojo.h"
#include "render/DojoFloor.h"

namespace mdojo {
struct PreparedRoom03mRecipe {
    std::string_view canonicalUri; // Always refers to the static selection table.
    mgfx::proc2a::DigitalDojoRecipe recipe;
};

inline constexpr PreparedRoom03mRecipe prepareRoom03mRecipe(std::string_view uri) {
    const auto selection = lookupRoom03mSelection(uri);
    if (!selection) throw std::invalid_argument(kRoom03mPolicyDescriptor.unknownRecipeError);
    mgfx::proc2a::DigitalDojoRecipe recipe;
    recipe.floorY = kDojoDeckY;
    if (selection->variant == Room03mRecipeVariant::PanelStudy ||
        selection->variant == Room03mRecipeVariant::PanelStudyReadable) {
        // Physical extent and texture cell density are independently authored.
        recipe.panelSize = mgfx::proc2a::DigitalDojoPanelSize{2.0f, 1.5f};
        // Match the panel aspect ratio so the square baked glyph cells stay square.
        recipe.rain.columns = 24;
        recipe.rain.rows = 18;
        recipe.rain.cellPixels = 8;
        recipe.rain.frameCount = 24;
        recipe.rain.framesPerSecond = 12;
        recipe.rain.density = .65f;
        recipe.readablePanelUvs = selection->variant == Room03mRecipeVariant::PanelStudyReadable;
    }
    recipe.rain.cycleMultiplier = selection->cycleMultiplier;
    recipe.rain.glyphMotion = selection->followStream
        ? mgfx::proc2a::CodeRainGlyphMotion::FollowStream
        : mgfx::proc2a::CodeRainGlyphMotion::FixedCells;
    switch (selection->columnFlow) {
        case Room03mColumnFlow::Uniform:
            recipe.rain.columnFlow = mgfx::proc2a::CodeRainColumnFlow::Uniform;
            break;
        case Room03mColumnFlow::Alternating:
            recipe.rain.columnFlow = mgfx::proc2a::CodeRainColumnFlow::Alternating;
            break;
        case Room03mColumnFlow::Seeded:
            recipe.rain.columnFlow = mgfx::proc2a::CodeRainColumnFlow::Seeded;
            break;
    }
    return {selection->canonicalUri, recipe};
}
inline mgfx::proc2a::DigitalDojoRecipe room03mRecipe(std::string_view uri) {
    return prepareRoom03mRecipe(uri).recipe;
}
inline mgfx::proc2a::Limits room03mLimits(const mgfx::proc2a::DigitalDojoRecipe& recipe) {
    auto limits = mgfx::proc2a::limitsFor(recipe.quality);
    // All resident flipbook materials count, even though only one frame draws.
    limits.materials = 48;
    return limits;
}
} // namespace mdojo
