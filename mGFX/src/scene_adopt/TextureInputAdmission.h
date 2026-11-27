#pragma once

#include "mgfx/scene/TextureDecode.h"

namespace mgfx::scene_adopt {

// Keep size admission paired with the source that supplied it. Embedded input
// owns a lease; filesystem input retains a path and is not a byte snapshot.
struct TextureInputAdmission {
    scene::ImageProbe probe;
    scene::ImageInput input;
};

} // namespace mgfx::scene_adopt
