#pragma once

// `Room03B` (`procedural2B://room03b?...`) URI Parser & Gameplay Keepout Adapter
// for `mDojoXR`.
//
// Bridges `mDojoXR` CLI / session URIs (`--room=room03b`,
// `--room="procedural2B://room03b?world=zen&density=1.2&seed=77"`) to
// `mGFX::procedural2B` world recipes while keeping the central saber/drone/wellness
// deck at `kDojoDeckY` 100% clear via `BoxDeckKeepoutField`.

#include <stdexcept>
#include <string>
#include <string_view>

#include "app/Room03bSelection.h"
#include "mgfx/procedural2B/core/Proc2BTypes.h"
#include "mgfx/procedural2B/core/SpatialKeepoutField.h"
#include "render/DojoFloor.h"

namespace mdojo::procedural2B {

using mdojo::kRoom03BCanonicalUri;
using mdojo::resolveRoom03BUri;

// Shared launch values stay independent of mGFX so all platform paths use the
// same parser even when procedural rendering is disabled at build time.
using Room03BWorldKind = room03b::WorldKind;

struct Room03BParsedRecipe : room03b::Recipe {
    std::string canonicalUri;
};

[[nodiscard]] inline Room03BParsedRecipe parseRoom03BRecipe(std::string_view rawUri) {
    const auto parsed = room03b::parse(rawUri);
    if (!parsed) throw std::invalid_argument(parsed.error().message);
    return {*parsed, room03b::canonicalUri(*parsed)};
}

// A compiled world's identity describes one reproducible candidate. Search effort
// is recorded separately and never becomes part of the winning content recipe.
inline void pinRoom03BRecipe(Room03BParsedRecipe& recipe,
                            mgfx::procedural2B::PerformanceTier tier) {
    room03b::pinRecipe(recipe, tier == mgfx::procedural2B::PerformanceTier::High
        ? room03b::Tier::High : room03b::Tier::Med);
    recipe.canonicalUri = room03b::canonicalUri(recipe);
}

// Central mDojoXR combat/wellness deck keepout field anchored at `kDojoDeckY`.
[[nodiscard]] inline mgfx::procedural2B::BoxDeckKeepoutField makeDojoDeckKeepoutField() noexcept {
    return mgfx::procedural2B::BoxDeckKeepoutField(
        /*center=*/{0.0f, kDojoDeckY + 1.85f, -2.0f},
        /*halfExtents=*/{3.9f, 2.0f, 5.8f},
        /*deckY=*/kDojoDeckY,
        /*flatFootingPaddingXZ=*/0.45f);
}

} // namespace mdojo::procedural2B
