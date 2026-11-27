#pragma once

#include <cstddef>

namespace mgfx::scene {

// A value snapshot, not a resource owner or queue reservation. Keep these
// units independent of native handles so CPU policies can consume estimates
// without importing the renderer that produced them.
struct SceneReplayCost {
    std::size_t queueItems = 0;
    std::size_t dynamicInstanceBytes = 0;
};

} // namespace mgfx::scene
