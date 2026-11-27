#pragma once

#include "mgfx/procedural2A/Types.h"

namespace mgfx::proc2a::detail {
// Shared structural checks; product-specific policies and capabilities follow.
void validateRecipeStructure(const Recipe&,const Limits&);
}
