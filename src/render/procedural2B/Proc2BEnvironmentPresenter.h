#pragma once

// Procedural 2B (`Room03B` / `procedural2B://...`) 3-domain environment presenter seam.
//
// Implemented in `Proc2BEnvironmentPresenter.cpp` when `MDOJO_HAS_PROC2B=1`.

#include <memory>
#include <string>
#include <string_view>

#include "assets/DojoAssetLibrary.h"
#include "assets/style/SceneStyle.h"
#include "mgfx/Engine.h"
#include "render/DojoSceneProfile.h"
#include "render/DojoVisualConfig.h"
#include "render/IEnvironmentPresenter.h"

namespace mdojo {

[[nodiscard]] std::unique_ptr<IEnvironmentPresenter> makeProc2BEnvironmentPresenter(
    DojoAssetLibrary& assets,
    mgfx::Engine& engine,
    const std::string& roomAssetPath,
    const DojoVisualConfig& requestedVisual,
    const DojoSceneProfile& profile,
    const style::SceneStyleAssetLoadPolicy& styleLoadPolicy);

} // namespace mdojo
