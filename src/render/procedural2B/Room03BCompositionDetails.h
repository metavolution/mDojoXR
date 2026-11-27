#pragma once

#include "mgfx/procedural2B/core/SceneCompiler.h"

namespace mdojo::procedural2B {

struct Room03BCompiledComposition;

namespace detail {

// Seal the canonical winner and ordered domain receipts into the v2 identity.
void sealRoom03BCompositionFacts(
    Room03BCompiledComposition& out,
    const mgfx::procedural2B::ResolvedProc2BBudget& totalBudget,
    double compileMs);

} // namespace detail
} // namespace mdojo::procedural2B
