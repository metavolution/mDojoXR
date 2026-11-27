#pragma once
#include <string_view>
#include "app/Room03b2RecipeGrammar.h"
#include "render/DojoSceneProfile.h"
#include "render/procedural2B/Room03B2Facts.h"
#include "mgfx/procedural2B/worlds/CompositionPipeline.h"

namespace mdojo::procedural2B {
struct Room03B2CompiledComposition {
    room03b2::Recipe requested;
    room03b2::Recipe effective;
    mgfx::procedural2B::worlds::CompiledComposition composition;
    Room03B2Facts facts;
};
[[nodiscard]] Room03B2CompiledComposition compileRoom03B2Composition(
    std::string_view uri, const DojoSceneProfile& profile, bool allowSelectiveUnlit);
} // namespace mdojo::procedural2B
