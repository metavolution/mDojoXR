#pragma once

#include <cstddef>
#include <span>

#include "mgfx/scene/Scene.h"

namespace mdojo {

// Cold native-adoption derivative only. Producer scenes and their sealed report
// remain unchanged. Rejects unsupported frame shapes instead of dropping data.
[[nodiscard]] mgfx::scene::Scene prepareRoom03mSharedFrames(
    std::span<const mgfx::scene::Scene> frames, std::size_t expectedFrames);

} // namespace mdojo
