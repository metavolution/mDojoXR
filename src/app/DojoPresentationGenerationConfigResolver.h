#pragma once

// Resolve host-neutral product presentation intent into one renderer+scene
// generation config.
//
// Desktop WSI and Quest/OpenXR differ in transport/lifecycle, but they should
// not independently reinterpret the same AppOptions into scene assets, visual
// toggles, HUD font identity, or public graphics selection. Keeping that
// mapping here gives those product semantics one composition-edge authority.
// Host-specific policy is intentionally applied *after* this function: desktop
// ambient/IBL diagnostics, swapchain/present mode, OpenXR validation, and XR
// transport ownership do not belong in this value resolver.

#include <algorithm>
#include <cstdint>
#include <string_view>
#include <stdexcept>

#include "app/AppOptions.h"
#include "app/GraphicsQualityPolicy.h"
#include "app/SceneAssetSelection.h"
#include "render/DojoPresentationGeneration.h"
#include "render/DojoVisualProfile.h"
#include "render/DojoForestAstraRoom.h"

namespace mdojo {

struct DojoPresentationGenerationRequest {
    ResolvedGraphicsQuality graphics = resolveGraphicsQuality(
        GraphicsProfile::Desktop, GraphicsDetail::High);
    bool hudEnabled = false;
    std::string_view hudFontPath{};
    float hudFontPixelHeight = 40.0f;
};

[[nodiscard]] inline DojoPresentationGenerationConfig
resolveDojoPresentationGenerationConfig(
    const AppOptions& options,
    const DojoPresentationGenerationRequest& request) {
    DojoPresentationGenerationConfig config;

    // Product/render semantics shared by every transport.
    config.graphics = request.graphics;
    config.sceneRenderScale = options.sceneRenderScale;
    config.room01sContent = options.room01sContent;
    config.room01sGeometry = options.room01sGeometry;
    config.room01sPrototype3 = options.room01sPrototype3;
    if (options.room01sGeometry == Room01sGeometry::ShellV1 &&
        (options.metaImmortal || options.wellness ||
         options.preflightCommand != PreflightCommand::None)) {
        throw std::invalid_argument("Room01s shell-v1 currently supports Basic presentation only, without asset preflight");
    }
    config.directDitherEnabled = options.directDitherEnabled;
    config.visualProfile = dojoVisualProfile();
    config.hudEnabled = request.hudEnabled;
    if (request.hudEnabled && !request.hudFontPath.empty()) {
        config.hudFontPath.assign(request.hudFontPath);
    }
    config.hudFontPixelHeight = request.hudFontPixelHeight;

    const SceneAssetSelection assets = selectSceneAssets(options);
    config.roomAssetPath = assets.roomAssetPath;
    
    config.saberAssetPath = assets.saberAssetPath;
    if (assets.usesForestRoom) {
        config.visualProfile = assets.roomAssetPath == kProceduralForestAstraRoomUri
            ? dojoForestAstraVisualProfile() : dojoForestVisualProfile();
    }
    config.sceneThemePath = resolveSceneThemePath(options.assetDir, options.sceneTheme);

    // Keep authored CLI syntax out of renderer/scene owners. The renderer sees
    // one bounded visual value regardless of whether the host is WSI or XR.
    config.visual.hexGlow = options.visualGlow;
    config.visual.saberTrail = options.visualSaberTrail;
    config.visual.meleeGlowComfort = options.meleeGlowComfort;
    config.visual.ledBars = options.visualLed;
    config.visual.starfield = options.visualStars;
    config.visual.starCount = static_cast<std::uint32_t>(
        std::max(0, options.starCount));
    config.visual.nebulaCount = options.visualNebula
        ? static_cast<std::uint32_t>(std::max(0, options.nebulaCount))
        : 0u;
    config.visual.animated = options.animatedDojo;

    return config;
}

}  // namespace mdojo
