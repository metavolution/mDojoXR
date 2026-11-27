#pragma once

// The one seam where mDojoXR data becomes mGFX draw calls.
// Gameplay/tracking code never touches Drawable directly; it produces
// plain transforms and this bridge submits them.

#include "mgfx/Engine.h"
#include "mgfx/scene/SceneDraw.h"

namespace mdojo {

// Product seam: mDojo owns placement/tint semantics; mGFX owns canonical
// replay of SceneHandle object metadata into draw submissions.
using mgfx::scene::drawSceneHandle;

}  // namespace mdojo
