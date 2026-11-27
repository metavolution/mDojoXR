#pragma once

#include <memory>
#include <string>

#include "assets/DojoAssetLibrary.h"
#include "assets/style/SceneStyle.h"
#include "mgfx/Engine.h"
#include "render/DojoSceneProfile.h"
#include "render/DojoVisualConfig.h"
#include "render/IEnvironmentPresenter.h"

namespace mdojo {

[[nodiscard]] std::unique_ptr<IEnvironmentPresenter> makeRoom03B2EnvironmentPresenter(
    DojoAssetLibrary& assets,
    mgfx::Engine& engine,
    const std::string& roomAssetPath,
    const DojoVisualConfig& requestedVisual,
    const DojoSceneProfile& profile,
    const style::SceneStyleAssetLoadPolicy& styleLoadPolicy);

} // namespace mdojo
