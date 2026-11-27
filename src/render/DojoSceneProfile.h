#pragma once

// Construction-time content admission for the small built-in dojo scene.
//
// This is intentionally a value object, not another renderer-quality system.
// The app-level GraphicsQualityPolicy resolves exactly one profile/detail pair
// and carries the resulting DojoSceneProfile beside the mGFX tier and resolved
// style budgets. DojoScene consumes these already-resolved facts and never
// reinterprets "mobile", "high", GPU names, or command-line strings.
//
// The profile controls only presentation resources. Gameplay collision,
// tracking, recording, room scale, and canonical session state are unaffected.

#include <cstdint>
#include <memory>

#include "assets/style/SceneStyle.h"
#include "assets/style/SceneStyleAssets.h"
#include "render/DojoHexFloor.h"
#include "render/Room01sContent.h"
#include "render/Room01sGeometry.h"
#include "render/forest/astra/AstraRenderBudget.h"
#include "render/forest/ForestRenderBudget.h"




namespace mdojo {

[[nodiscard]] inline HexFloorParams dojoBaselineDeckParams() {
    HexFloorParams params{};
    // Shared visual calibration. Platform/detail profiles may alter visual hex
    // scale and optional glow density, but the opaque deck remains one plane;
    // surface/grout appearance is owned by the cooked SceneStyle recipe.
    params.tileColor = mgfx::math::vec4(0.48f, 0.52f, 0.60f, 1.0f);
    params.glowWidth = 0.042f;
    params.glowColor = mgfx::math::vec4(0.20f, 1.55f, 2.00f, 1.0f);
    return params;
}

struct DojoSceneProfile {
    // Selected semantic recipe plus the existing graphics authority's resolved
    // visual target/detail. The presenter consumes this value without guessing.
    // Immutable cold-prepared selection. Shared ownership keeps graphics
    // receipts noexcept-copyable across the native generation commit.
    
    
    forest::astra::AstraRenderBudget astraBudget{};
    forest::ForestRenderBudget forestBudget{};
    HexFloorParams deck = dojoBaselineDeckParams();
    // Resolved by the product generation after graphics selection. The public
    // graphics value remains unchanged; reconstruction repeats this resolution.
    Room01sGeometry room01sGeometry = Room01sGeometry::Imported;
    Room01sContent room01sContent = Room01sContent::Reference;
    bool room01sPrototype3 = false; // explicit experimental static-submission path
    bool analyticUnlitFloor = false; // admitted procedural floor; independent of Room01s3 identity
    // Product art intent, resolved per generation. Required local cues must be
    // admitted independently of direct/composite selection, or construction fails.
    bool localGameplayGlowRequired = false;

    // SceneStyle consumes the same already-resolved quality authority as the
    // procedural scene. This prevents texture/material residency from becoming
    // a second hidden quality system.
    style::SceneStyleCompilePolicy stylePolicy{};
    // Authored family branch, chosen by the same public graphics authority.
    // Keep this explicit; native encoding/edge preferences do not imply it.
    style::SurfaceTarget styleTarget = style::SurfaceTarget::Mobile;
    // Logical recipe ids are target-neutral. The public graphics resolver sets
    // one preferred native encoding + target edge; the active Engine later
    // intersects this intent with exact sampled/filterable device support.
    style::SceneStyleTextureEncoding preferredStyleTextureEncoding =
        style::SceneStyleTextureEncoding::Rgba8;
    std::uint32_t preferredStyleTextureEdge = 512;

    // Derived from the *effective* mGFX renderer quality, not an independent
    // content toggle. Even Desktop Low uses Standard's bloom; Mobile Low has
    // none. The gameplay material palette consumes this once at construction.
    bool meleeGlowBloomEnabled = false; // conservative when no resolved policy is supplied

    // Caps apply after operator/content requests. A cap is deterministic: the
    // procedural generators already emit a stable prefix from their fixed seed.
    std::uint32_t maxStarCount = 1500;
    std::uint32_t maxNebulaCount = 5;

    // Deterministic presentation enrichment. These are hard construction-time
    // ceilings inherited from the same public graphics selection as renderer
    // quality and style residency; the generator may deliberately use less.
    std::uint32_t maxDecorationTriangles = 5'000;
    std::uint32_t maxDecorationInstances = 32;
    std::uint32_t maxDecorationBatches = 4;

    // Already-resolved semantic composition/detail facts. These are not another
    // quality system: GraphicsQualityPolicy chooses them once beside the budgets
    // above. Stable anchor ids ensure increasing density reveals additional
    // authored anchors without reshuffling already-present decorations.
    std::uint32_t maxStructuralDecorationStations = 2;
    std::uint32_t maxCrystalDecorationAnchors = 4;
    std::uint32_t crystalShardsPerAnchor = 4;
    std::uint32_t crystalRadialSides = 4;
    bool admitChamferedStructuralDecorations = false;

    // Physical transmission is a deliberately tiny, construction-time content
    // slice rather than a blanket material toggle. Zero keeps every decorative
    // crystal on the opaque mineral path. Desktop High admits only a few
    // distributed hero shards so translucent sorting/overdraw stays bounded.
    std::uint32_t maxTransmissiveCrystalInstances = 0;

    // Tiny built-in gameplay/fallback primitives may scale their tessellation
    // with the same content authority. These are construction-time only.
    std::uint32_t saberBladeRadialSegments = 16;
    std::uint32_t sphereMeridians = 32;
    std::uint32_t sphereParallels = 16;

    // False means the resource is not allocated at all, not merely skipped at
    // draw time. This keeps the Low/mobile profile honest about scene cost.
    bool admitHexGlow = true;
    // When true and hexGlow is admitted, the periodic 11-mip hex-glow coverage
    // mask is bound directly to m_hexFloor's emissive texture slot rather than
    // spawning a second full-floor (32m x 40m) alpha-blended translucent plane.
    bool fuseHexGlowIntoDeck = false;
    bool admitLedBars = true;
    bool admitStarfield = true;
    // Set by `GraphicsProfile::Mobile` + `GraphicsDetail::Medium` (`mobile-medium`):
    // bounds sub-pixel Procedural 2B geometry & architectural tile resolution for 72 Hz
    // Quest 3 rooms while preserving 100% CorePbr materials, shadows, and 4x MSAA.
    bool mobileMediumBudget = false;
};

}  // namespace mdojo
