#include "app/DesktopPresentationRecipeResolver.h"

#include <filesystem>
#include <string_view>

#include "app/DojoPresentationGenerationConfigResolver.h"
#include "assets/DojoEnvironmentIbl.h"

namespace mdojo {
namespace {

[[nodiscard]] mgfx::Engine::MeshAmbientProbe toEngineAmbientProbe(
    AmbientProbe probe) noexcept {
    switch (probe) {
        case AmbientProbe::Zero: return mgfx::Engine::MeshAmbientProbe::Zero;
        case AmbientProbe::AnalyticalSky: return mgfx::Engine::MeshAmbientProbe::AnalyticalSky;
        case AmbientProbe::EnvironmentIrradiance:
            return mgfx::Engine::MeshAmbientProbe::EnvironmentIrradiance;
        case AmbientProbe::RoomReflection:
            return mgfx::Engine::MeshAmbientProbe::EnvironmentFull;
        case AmbientProbe::Stable: return mgfx::Engine::MeshAmbientProbe::Stable;
    }
    return mgfx::Engine::MeshAmbientProbe::Stable;
}

}  // namespace

DesktopPresentationRecipe resolveDesktopPresentationRecipe(
    const AppOptions& options,
    const DesktopQualityResolution& quality,
    AmbientProbe activeAmbientProbe,
    const char* hudFont,
    bool hudEnabled) {
    DesktopPresentationRecipe recipe;
    recipe.frameLoop.gpuTiming = options.gfxProfile != GfxProfileMode::Off;
    recipe.swapchain.preferMailbox = !options.noVsync;
    recipe.swapchain.preferImmediate = options.noVsync;

    // The product renderer reaches the WSI image only during final color
    // composition/text. Declare that boundary so generic FrameLoop work before
    // final color is not unnecessarily serialized behind image acquisition.
    recipe.frameLoop.desktopAcquireWaitStageMask =
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;

    recipe.generation = resolveDojoPresentationGenerationConfig(
        options,
        DojoPresentationGenerationRequest{
            .graphics = quality.graphics,
            .hudEnabled = hudEnabled,
            .hudFontPath = hudFont != nullptr ? std::string_view{hudFont}
                                              : std::string_view{},
            .hudFontPixelHeight = 40.0f,
        });

    // Ambient/IBL selection is desktop diagnostic/presentation policy, not a
    // product scene-content semantic. Apply it after the shared generation
    // resolver so Quest does not inherit desktop probe ownership accidentally.
    recipe.generation.meshAmbientProbe = toEngineAmbientProbe(activeAmbientProbe);

    if (activeAmbientProbe == AmbientProbe::RoomReflection) {
        namespace fs = std::filesystem;
        const fs::path manifestPath = fs::path(options.assetDir) / "environments" /
            "dojo-room-reflection-v1" / "manifest.json";
        const DojoEnvironmentIblAsset environment =
            loadDojoEnvironmentIbl(manifestPath);
        recipe.generation.environmentIblPayload = environment.payload;
        recipe.generation.environmentIblId = environment.id;
        recipe.generation.environmentIblSha256 = environment.payloadSha256;
    }

    return recipe;
}

}  // namespace mdojo
