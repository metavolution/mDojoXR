#pragma once

// Shared construction intent for runtime and CPU authoring/preflight. This
// layer has no Engine dependency; native support belongs to the device adapter.

#include "render/DojoSceneProfile.h"

namespace mdojo {

// Device-free intent also serves preflight. Its format set deliberately stays
// on the portable RGBA reference; only an Engine can supply native capabilities.
[[nodiscard]] inline style::SceneStyleAssetLoadPolicy resolveDojoStyleTextureIntent(
    const DojoSceneProfile& profile,
    const std::filesystem::path& themePath = {}) {
    style::SceneStyleAssetLoadPolicy out;
    out.themePath = themePath; // Empty means explicitly unstyled, never implicit Solarpunk.
    out.target = profile.styleTarget;
    out.maxReferencedTextureBytes = profile.stylePolicy.maxStyleTextureBytes;
    out.variants.preferredEdge = profile.preferredStyleTextureEdge;

    if (profile.preferredStyleTextureEncoding == style::SceneStyleTextureEncoding::Rgba8) {
        out.variants.encodingPreference[0] = style::SceneStyleTextureEncoding::Rgba8;
        out.variants.encodingPreferenceCount = 1;
    } else {
        out.variants.encodingPreference[0] = profile.preferredStyleTextureEncoding;
        out.variants.encodingPreference[1] = style::SceneStyleTextureEncoding::Rgba8;
        out.variants.encodingPreferenceCount = 2;
    }

    return out;
}

}  // namespace mdojo
