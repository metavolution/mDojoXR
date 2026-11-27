#pragma once

// Compatibility adapter from the historical desktop `--quality=<mGFX tier>`
// CLI to the app's shared Profile x Detail graphics policy. New settings/UI
// code should use GraphicsQualityPolicy directly; this adapter keeps existing
// recorded desktop provenance stable while migration is incremental.

#include <string_view>

#include "app/AppOptions.h"
#include "app/GraphicsQualityPolicy.h"

namespace mdojo {

using DesktopQualityResolution = GraphicsQualityResolution;

inline DesktopQualityResolution resolveDesktopQuality(std::string_view requested) {
    // High is the normal product default; Low is an explicit debug/test choice.
    if (requested.empty()) {
        return {
            .requested = "default",
            .effective = "high",
            .graphics = resolveGraphicsQuality(GraphicsProfile::Desktop,
                                               GraphicsDetail::High),
        };
    }

    if (requested == "basic") {
        return {requested, "basic", true, false, false,
                resolveGraphicsQuality(GraphicsProfile::Mobile, GraphicsDetail::Low)};
    }
    if (requested == "mobile") {
        return {requested, "mobile", true, false, false,
                resolveGraphicsQuality(GraphicsProfile::Mobile, GraphicsDetail::High)};
    }
    if (requested == "standard") {
        return {requested, "standard", true, false, false,
                resolveGraphicsQuality(GraphicsProfile::Desktop, GraphicsDetail::Low)};
    }
    if (requested == "high") {
        return {requested, "high", true, false, false,
                resolveGraphicsQuality(GraphicsProfile::Desktop, GraphicsDetail::High)};
    }
    // Ultra remains outside the public policy and is intentionally collapsed to
    // normal High tier rather than becoming a hidden fifth mode.
    if (requested == "ultra") {
        return {requested, "high", true, true, false,
                resolveGraphicsQuality(GraphicsProfile::Desktop, GraphicsDetail::High)};
    }

    return {"invalid", "high", true, false, true,
            resolveGraphicsQuality(GraphicsProfile::Desktop, GraphicsDetail::High)};
}

// Public Profile/Detail options supersede the legacy tier adapter. Supplying
// only one dimension intentionally inherits the other dimension from the
// compatibility result, which makes incremental CLI migration predictable.
inline DesktopQualityResolution resolveDesktopQuality(const AppOptions& options) {
    const bool profileExplicit = !options.graphicsProfile.empty();
    const bool detailExplicit = !options.graphicsDetail.empty();
    if (!profileExplicit && !detailExplicit &&
        options.room01sRenderRecipe == Room01sRenderRecipe::Auto) {
        return resolveDesktopQuality(options.quality);
    }

    DesktopQualityResolution base = resolveDesktopQuality(options.quality);
    // A complete public pair is authoritative even if an obsolete/invalid
    // legacy flag is also present. With a partial pair, the compatibility
    // adapter still provides the unspecified dimension and its diagnostics.
    bool invalid = (!profileExplicit || !detailExplicit) && base.invalid;
    ResolvedGraphicsQuality selected = base.graphics;

    GraphicsProfile profile = selected.profile;
    if (profileExplicit) {
        if (!parseGraphicsProfile(options.graphicsProfile, profile)) invalid = true;
        else selected = resolveGraphicsQuality(profile, selected.detail);
    }

    GraphicsDetail detail = selected.detail;
    if (detailExplicit) {
        if (!parseGraphicsDetail(options.graphicsDetail, detail)) invalid = true;
        else selected = resolveGraphicsQuality(selected.profile, detail);
    }

    selected = resolveGraphicsQuality(selected.profile, selected.detail, selected.glow,
                                      options.room01sRenderRecipe);
    DesktopQualityResolution out = describeGraphicsQuality(selected);
    out.explicitRequest = true;
    out.invalid = invalid;
    out.downgraded = (!profileExplicit || !detailExplicit) && base.downgraded;
    if (invalid) out.requested = "invalid";
    return out;
}

}  // namespace mdojo
