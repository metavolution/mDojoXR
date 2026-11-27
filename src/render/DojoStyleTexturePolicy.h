#pragma once

// Product bridge between the public Mobile/Desktop content intent and the
// exact immutable TexturePayload formats admitted by the active mGFX device.
//
// SceneStyleAssets stays Vulkan-free: it receives one small value policy with
// ordered encoding preference + exact format support. The renderer remains
// unaware of theme/manifest terminology, and authoring code never guesses GPU
// capabilities from a platform name.

#include <array>
#include <cstddef>

#include "mgfx/Engine.h"
#include "render/DojoStylePreparationPolicy.h"

namespace mdojo {

[[nodiscard]] inline style::SceneStyleAssetLoadPolicy resolveDojoStyleTextureLoadPolicy(
    const mgfx::Engine& engine,
    const DojoSceneProfile& profile,
    const std::filesystem::path& themePath = {}) {
    auto out = resolveDojoStyleTextureIntent(profile, themePath);
    constexpr std::array formats{
        mgfx::scene::TexturePayloadFormat::Rgba8Unorm,
        mgfx::scene::TexturePayloadFormat::Rgba8Srgb,
        mgfx::scene::TexturePayloadFormat::Bc7Unorm,
        mgfx::scene::TexturePayloadFormat::Bc7Srgb,
        mgfx::scene::TexturePayloadFormat::Astc6x6Unorm,
        mgfx::scene::TexturePayloadFormat::Astc6x6Srgb,
    };
    for (const auto format : formats) {
        out.variants.supportedFormats[static_cast<std::size_t>(format)] =
            engine.supportsTexturePayloadFormat(format);
    }
    return out;
}

}  // namespace mdojo
