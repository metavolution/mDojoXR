#pragma once

// Shared app-level graphics policy for both desktop and standalone XR.
//
// Public intent is deliberately two-dimensional:
//   Profile = Mobile | Desktop   (device/rendering envelope)
//   Detail  = Low    | High      (fidelity inside that envelope)
//
// mGFX's Basic/Mobile/Standard/High names remain implementation vocabulary.
// Scene preparation consumes the *same* resolved value, so renderer effects and
// authored-content budgets cannot drift into two independent quality systems.
// A retained cold Room01s recipe refines graph/glow/AA within Mobile; it does
// not change the public fidelity envelope or original-room defaults.

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "mgfx/RenderQuality.h"
#include "app/Room01sRenderRecipe.h"
#include "render/DojoSceneProfile.h"

namespace mdojo {

enum class GraphicsProfile : std::uint8_t {
    Mobile,
    Desktop,
};

enum class GraphicsDetail : std::uint8_t {
    Low,
    Medium,
    High,
};

/// Shared Mobile DirectForward tier policy used by both app quality resolution
/// and pre-Engine world render contracts (`applyMediumShadowTune` activates
/// the 768 Hard1Tap single-cascade shadow tune for `WorldRenderContract`).
template <typename QualityLike>
inline void applyMobileDirectTierPolicy(
    QualityLike& quality,
    GraphicsDetail detail,
    std::uint32_t highDirectSamples,
    bool applyMediumShadowTune) noexcept {
    quality.presentationPath = mgfx::PresentationPath::DirectForward;
    if (detail == GraphicsDetail::Low) {
        quality.directForwardSamples = 1u;
    } else if (detail == GraphicsDetail::Medium) {
        quality.directForwardSamples = 2u;
        if (applyMediumShadowTune) {
            if constexpr (requires { quality.shadowMapSize = 768u; }) {
                quality.shadowMapSize = 768u;
            }
            if constexpr (requires {
                              quality.shadowFilterMode = mgfx::ShadowFilterMode::Hard1Tap;
                          }) {
                quality.shadowFilterMode = mgfx::ShadowFilterMode::Hard1Tap;
            }
        }
    } else {
        quality.directForwardSamples = highDirectSamples;
    }
}

[[nodiscard]] constexpr std::string_view graphicsProfileName(
    GraphicsProfile profile) noexcept {
    switch (profile) {
        case GraphicsProfile::Mobile: return "mobile";
        case GraphicsProfile::Desktop: return "desktop";
    }
    return "mobile";
}

[[nodiscard]] constexpr std::string_view graphicsDetailName(
    GraphicsDetail detail) noexcept {
    switch (detail) {
        case GraphicsDetail::Low: return "low";
        case GraphicsDetail::Medium: return "medium";
        case GraphicsDetail::High: return "high";
    }
    return "low";
}

[[nodiscard]] constexpr std::string_view graphicsSelectionName(
    GraphicsProfile profile, GraphicsDetail detail) noexcept {
    if (profile == GraphicsProfile::Mobile) {
        switch (detail) {
            case GraphicsDetail::Low: return std::string_view{"mobile-low"};
            case GraphicsDetail::Medium: return std::string_view{"mobile-medium"};
            case GraphicsDetail::High: return std::string_view{"mobile-high"};
        }
        return std::string_view{"mobile-low"};
    }
    switch (detail) {
        case GraphicsDetail::Low: return std::string_view{"desktop-low"};
        case GraphicsDetail::Medium: return std::string_view{"desktop-medium"};
        case GraphicsDetail::High: return std::string_view{"desktop-high"};
    }
    return std::string_view{"desktop-low"};
}

[[nodiscard]] inline bool parseGraphicsProfile(
    std::string_view text, GraphicsProfile& out) noexcept {
    if (text == "mobile") {
        out = GraphicsProfile::Mobile;
        return true;
    }
    if (text == "desktop") {
        out = GraphicsProfile::Desktop;
        return true;
    }
    return false;
}

[[nodiscard]] inline bool parseGraphicsDetail(
    std::string_view text, GraphicsDetail& out) noexcept {
    if (text == "low") {
        out = GraphicsDetail::Low;
        return true;
    }
    if (text == "medium") {
        out = GraphicsDetail::Medium;
        return true;
    }
    if (text == "high") {
        out = GraphicsDetail::High;
        return true;
    }
    return false;
}

// Mobile glow/presentation option (plan: docu/PLAN-QUEST3-ROOM01-PRESENTATION-
// PATH-FOVEATION-AND-DIRECT-FORWARD-2026-10-21.md §8).
//   ModeledHalo      — no screen-space bloom; glow comes from authored emissive
//                      halo geometry. Requests mGFX DirectForward (MSAA into the
//                      eye image, tonemap in mesh.frag, no composition pass).
//   ScreenSpaceBloom — the established HDR → bloom → composition path.
// Only the Mobile profile consumes this option; Desktop keeps its tier bloom.
enum class GlowMode : std::uint8_t {
    ModeledHalo,
    ScreenSpaceBloom,
};

// Ordinary launches retain bloom. Promotion is a separately qualified Room01s
// decision; source presence alone must not change original-room defaults.
inline constexpr GlowMode kDefaultMobileGlowMode = GlowMode::ScreenSpaceBloom;

[[nodiscard]] constexpr std::string_view glowModeName(GlowMode mode) noexcept {
    switch (mode) {
        case GlowMode::ModeledHalo: return "halo";
        case GlowMode::ScreenSpaceBloom: return "bloom";
    }
    return "bloom";
}

[[nodiscard]] inline bool parseGlowMode(std::string_view text, GlowMode& out) noexcept {
    if (text == "halo") {
        out = GlowMode::ModeledHalo;
        return true;
    }
    if (text == "bloom") {
        out = GlowMode::ScreenSpaceBloom;
        return true;
    }
    return false;
}

// Preparation-side ceiling. These are admission limits, not allocations to
// fill and not performance claims. Keeping them beside the renderer request is
// the important architectural property; scene-style code receives one resolved
// authority instead of reconstructing quality from tier strings.
struct GraphicsContentBudget {
    std::uint32_t typicalTextureEdge = 512;
    std::uint32_t targetTextureMiB = 8;
    std::uint32_t maxTextureMiB = 12;
    std::uint32_t maxDecorationTriangles = 5'000;
    std::uint32_t maxDecorationInstances = 32;
    std::uint32_t maxAddedBatches = 4;
    std::uint32_t maxResolvedMaterials = 16;
    std::uint32_t maxAdditionalTangentVertices = 96'000;
    std::uint32_t maxPartitionAdditionalMeshes = 8;
    std::uint32_t maxPartitionAdditionalObjects = 8;
    std::uint32_t maxPartitionAdditionalVertices = 48'000;
    // Complete draw-list storage, distinct from decoration instances/batches.
    // An engineering admission envelope, not a GPU deadline or arbitrary-asset
    // fit guarantee. Both Mobile details share 4096; Desktop shares 8192.
    std::uint32_t maxDrawItemsPerFrame = 4096;
    // =========================================================================
    // [EDUCATIONAL: Tile-Based Deferred Rendering (TBDR) vs. 2-Phase HZB Culling]
    // -------------------------------------------------------------------------
    // Hardware Model:
    //   Standalone XR headsets (e.g., Meta Quest 3 / Adreno 740) use Tile-Based
    //   Deferred Rendering (TBDR). The framebuffer is partitioned into tiles
    //   rendered inside fast on-chip SRAM (GMEM). Splitting opaque rendering
    //   into EarlyOpaque -> Compute HZB Depth Pyramid -> LateOpaque forces the
    //   GPU to flush full-resolution depth/color tiles to external LPDDR5X DRAM
    //   after EarlyOpaque and reload them (`VK_ATTACHMENT_LOAD_OP_LOAD`) for
    //   LateOpaque and Translucent passes.
    //
    // Execution Strategy:
    //   Setting `maxCullingDrawsPerFrame = 0` routes all opaque geometry through
    //   direct single-pass playback, eliminating `EarlyCull`, `HZBBuild`,
    //   `LateCull`, and `LateOpaqueScene` (plus HZB pyramid VRAM allocation) and
    //   allowing Opaque + Translucent draws to fuse into a single GMEM tile pass.
    //   Desktop High retains `4096` to exercise two-phase GPU indirect occlusion
    //   culling for large multi-room/high-complexity scenes.
    // =========================================================================
    std::uint32_t maxCullingDrawsPerFrame = 0;
};

struct GraphicsRendererFeatures {
    // Extra renderer-owned resources admitted above the base mGFX tier. Keep
    // these explicit and sparse: a public High label is not permission to turn
    // on every experimental renderer switch.
    bool refraction = false;
    bool bloom = false;
    bool translucency = false;
};

struct ResolvedGraphicsQuality {
    GraphicsProfile profile = GraphicsProfile::Mobile;
    GraphicsDetail detail = GraphicsDetail::Low;
    GlowMode glow = kDefaultMobileGlowMode;
    mgfx::QualityTier rendererTier = mgfx::QualityTier::Basic;
    GraphicsRendererFeatures rendererFeatures{};
    GraphicsContentBudget content{};
    DojoSceneProfile scene{};
    Room01sRenderRecipe room01sRecipe = Room01sRenderRecipe::Auto;

    [[nodiscard]] std::string_view profileName() const noexcept {
        return graphicsProfileName(profile);
    }
    [[nodiscard]] std::string_view detailName() const noexcept {
        return graphicsDetailName(detail);
    }
};

[[nodiscard]] inline ResolvedGraphicsQuality resolveGraphicsQuality(
    GraphicsProfile profile, GraphicsDetail detail,
    GlowMode glow = kDefaultMobileGlowMode,
    Room01sRenderRecipe room01sRecipe = Room01sRenderRecipe::Auto) {
    ResolvedGraphicsQuality out{};
    out.profile = profile;
    out.detail = detail;
    out.glow = glow;
    out.room01sRecipe = room01sRecipe;
    if (profile == GraphicsProfile::Mobile) {
        // A named recipe selects complete graph/glow intent, independent of
        // argument order or the legacy glow extra. Native admission can still
        // fall back or reduce samples; accepted facts remain Engine-owned.
        if (room01sRecipe == Room01sRenderRecipe::CompositeFxaa)
            out.glow = GlowMode::ScreenSpaceBloom;
        else if (room01sRecipe == Room01sRenderRecipe::Direct2 ||
                 room01sRecipe == Room01sRenderRecipe::Direct4)
            out.glow = GlowMode::ModeledHalo;
    }

    const auto bindStyleBudget = [&out]() {
        // Original forest demand: omit broad translucent sunbeam ribbons, which
        // wash out the Desktop view. Custom recipes may still opt into shafts.
        // Fidelity changes are separate experiments, never inferred from the
        // decoration triangle cap or crystal transmission admission.
        out.scene.forestBudget = {};
        if (out.profile == GraphicsProfile::Desktop) {
            out.scene.forestBudget = {
                .terrainGridX = 104, .terrainGridZ = 116, .textureEdge = 128,
                .maxTrees = 40, .maxBoulders = 22, .maxFerns = 76,
                .maxGrassClusters = 220, .flowerColonies = 12, .flowersPerColony = 8,
                .petals = 420, .sunbeams = false, .extendedPbr = true};
        }
        // Explicit Astra demand. Preserve today's effective content on both
        // details until device measurements justify a density/detail change.
        // Decoration/crystal budgets must never infer a forest quality level.
        out.scene.astraBudget = {};
        if (out.profile == GraphicsProfile::Desktop) {
            out.scene.astraBudget = {
                .terrainGridX = 104, .terrainGridZ = 116, .textureEdge = 128,
                .maxTrees = 48, .maxBoulders = 22, .maxFerns = 152,
                .maxGrassClusters = 660, .flowerColonies = 8, .flowersPerColony = 6,
                .canopyShadowLeafStride = 1, .fernShadowCasterRadius = 64};
        }
        constexpr std::size_t kMiB = 1024u * 1024u;
        out.scene.styleTarget = out.profile == GraphicsProfile::Mobile
            ? style::SurfaceTarget::Mobile : style::SurfaceTarget::Desktop;
        out.scene.stylePolicy.maxStyleTextureBytes =
            static_cast<std::size_t>(out.content.maxTextureMiB) * kMiB;
        out.scene.stylePolicy.maxResolvedMaterials =
            static_cast<std::size_t>(out.content.maxResolvedMaterials);
        out.scene.stylePolicy.maxAdditionalTangentVertices =
            static_cast<std::size_t>(out.content.maxAdditionalTangentVertices);
        out.scene.stylePolicy.maxPartitionAdditionalMeshes =
            static_cast<std::size_t>(out.content.maxPartitionAdditionalMeshes);
        out.scene.stylePolicy.maxPartitionAdditionalObjects =
            static_cast<std::size_t>(out.content.maxPartitionAdditionalObjects);
        out.scene.stylePolicy.maxPartitionAdditionalVertices =
            static_cast<std::size_t>(out.content.maxPartitionAdditionalVertices);
        out.scene.maxDecorationTriangles = out.content.maxDecorationTriangles;
        out.scene.maxDecorationInstances = out.content.maxDecorationInstances;
        out.scene.maxDecorationBatches = out.content.maxAddedBatches;
        out.scene.preferredStyleTextureEdge = out.content.typicalTextureEdge;
        out.scene.preferredStyleTextureEncoding =
            out.profile == GraphicsProfile::Mobile
                ? style::SceneStyleTextureEncoding::Astc6x6
                : style::SceneStyleTextureEncoding::Bc7;
        // One renderer-quality authority also governs whether the existing
        // bloom pass can spread the melee sphere's HDR emission. This is
        // distinct from the authored energy-deck hex glow toggle.
        out.scene.meleeGlowBloomEnabled =
            mgfx::RenderQuality::fromTier(out.rendererTier).bloomEnabled ||
            out.rendererFeatures.bloom;
    };

    if (profile == GraphicsProfile::Mobile) {
        if (detail == GraphicsDetail::Low) {
            out.rendererTier = mgfx::QualityTier::Basic;
            out.content = {
                .typicalTextureEdge = 512,
                .targetTextureMiB = 8,
                .maxTextureMiB = 12,
                .maxDecorationTriangles = 5'000,
                .maxDecorationInstances = 32,
                .maxAddedBatches = 4,
                .maxResolvedMaterials = 12,
                .maxAdditionalTangentVertices = 96'000,
                .maxPartitionAdditionalMeshes = 8,
                .maxPartitionAdditionalObjects = 8,
                .maxPartitionAdditionalVertices = 48'000,
                .maxDrawItemsPerFrame = 4096,
                .maxCullingDrawsPerFrame = 0,
            };
            out.scene = {};
            out.scene.maxStarCount = 640;
            out.scene.maxNebulaCount = 1;
            out.scene.saberBladeRadialSegments = 12;
            out.scene.sphereMeridians = 20;
            out.scene.sphereParallels = 10;
            out.scene.maxStructuralDecorationStations = 2;
            out.scene.maxCrystalDecorationAnchors = 4;
            out.scene.crystalShardsPerAnchor = 4;
            out.scene.crystalRadialSides = 4;
            out.scene.admitChamferedStructuralDecorations = false;
            out.scene.admitHexGlow = false;
        } else {
            out.rendererTier = mgfx::QualityTier::Mobile;
            // Option 2A Pure GPU Sampling `mobile-medium` vs `mobile-high`:
            // Both `GraphicsDetail::Medium` and `GraphicsDetail::High` target
            // 2064x2208 native Quest 3 panel resolution; `Medium` selects 2x MSAA,
            // `768x768` 1-tap hardware bilinear `sampler2DShadow`, and
            // `mobileMediumBudget` (bounded 150k triangle envelope & 256px L2-resident
            // architectural tiles while keeping CorePbr, shadows, 512px hero floor
            // tiles, and canonical recipe URIs intact).
            out.rendererFeatures.bloom = out.glow == GlowMode::ScreenSpaceBloom;
            out.rendererFeatures.translucency = true;
            out.content = {
                .typicalTextureEdge = 1024,
                .targetTextureMiB = 16,
                .maxTextureMiB = 24,
                .maxDecorationTriangles = 10'000,
                .maxDecorationInstances = 64,
                .maxAddedBatches = 8,
                .maxResolvedMaterials = 16,
                .maxAdditionalTangentVertices = 128'000,
                .maxPartitionAdditionalMeshes = 12,
                .maxPartitionAdditionalObjects = 12,
                .maxPartitionAdditionalVertices = 96'000,
                .maxDrawItemsPerFrame = 4096,
                .maxCullingDrawsPerFrame = 0,
            };
            out.scene = {};
            out.scene.maxStarCount = 1200;
            out.scene.maxNebulaCount = 3;
            out.scene.saberBladeRadialSegments = 16;
            out.scene.sphereMeridians = 24;
            out.scene.sphereParallels = 12;
            out.scene.maxStructuralDecorationStations = 4;
            out.scene.maxCrystalDecorationAnchors = 6;
            out.scene.crystalShardsPerAnchor = 5;
            out.scene.crystalRadialSides = 5;
            out.scene.admitChamferedStructuralDecorations = false;
            out.scene.fuseHexGlowIntoDeck = true;
            out.scene.mobileMediumBudget = (detail == GraphicsDetail::Medium);
        }
        bindStyleBudget();
        return out;
    }

    if (detail == GraphicsDetail::Low) {
        out.rendererTier = mgfx::QualityTier::Standard;
        out.content = {
            .typicalTextureEdge = 1024,
            .targetTextureMiB = 64,
            .maxTextureMiB = 128,
            .maxDecorationTriangles = 40'000,
            .maxDecorationInstances = 128,
            .maxAddedBatches = 12,
            .maxResolvedMaterials = 24,
            .maxAdditionalTangentVertices = 256'000,
            .maxPartitionAdditionalMeshes = 20,
            .maxPartitionAdditionalObjects = 20,
            .maxPartitionAdditionalVertices = 192'000,
            .maxDrawItemsPerFrame = 8192,
            .maxCullingDrawsPerFrame = 0,
        };
        out.scene = {};
        out.scene.maxStarCount = 1500;
        out.scene.maxNebulaCount = 5;
        out.scene.saberBladeRadialSegments = 16;
        out.scene.sphereMeridians = 28;
        out.scene.sphereParallels = 14;
        out.scene.maxStructuralDecorationStations = 4;
        out.scene.maxCrystalDecorationAnchors = 8;
        out.scene.crystalShardsPerAnchor = 5;
        out.scene.crystalRadialSides = 6;
        out.scene.admitChamferedStructuralDecorations = true;
    } else {
        out.rendererTier = mgfx::QualityTier::High;
        out.content = {
            .typicalTextureEdge = 2048,
            .targetTextureMiB = 128,
            .maxTextureMiB = 256,
            .maxDecorationTriangles = 100'000,
            .maxDecorationInstances = 256,
            .maxAddedBatches = 24,
            .maxResolvedMaterials = 32,
            .maxAdditionalTangentVertices = 512'000,
            .maxPartitionAdditionalMeshes = 32,
            .maxPartitionAdditionalObjects = 32,
            .maxPartitionAdditionalVertices = 384'000,
            .maxDrawItemsPerFrame = 8192,
            .maxCullingDrawsPerFrame = 4096,
        };
        out.scene = {};
        out.scene.maxStarCount = 3000;
        out.scene.maxNebulaCount = 8;
        out.scene.saberBladeRadialSegments = 24;
        out.scene.sphereMeridians = 32;
        out.scene.sphereParallels = 16;
        out.scene.maxStructuralDecorationStations = 6;
        out.scene.maxCrystalDecorationAnchors = 12;
        out.scene.crystalShardsPerAnchor = 6;
        out.scene.crystalRadialSides = 8;
        out.scene.admitChamferedStructuralDecorations = true;

        // High focuses on stable opaque material detail and emissive crystals.
        // The existing transmission experiment is not part of the normal tier.
    }
    bindStyleBudget();
    return out;
}

// Platform inputs should express only logical toggle intent. Keeping this
// transformation beside the shared resolver prevents desktop keys and Quest
// controller bindings from drifting into different public quality semantics.
// If both toggles arrive at one host-admission boundary, they become one
// coherent latest-wins request rather than two artificial superseded requests.
[[nodiscard]] inline ResolvedGraphicsQuality applyGraphicsQualityToggles(
    const ResolvedGraphicsQuality& current,
    bool toggleDetail,
    bool toggleProfile) {
    GraphicsProfile profile = current.profile;
    GraphicsDetail detail = current.detail;
    if (toggleDetail) {
        detail = detail == GraphicsDetail::Low
            ? GraphicsDetail::High
            : GraphicsDetail::Low;
    }
    if (toggleProfile) {
        profile = profile == GraphicsProfile::Mobile
            ? GraphicsProfile::Desktop
            : GraphicsProfile::Mobile;
    }
    return resolveGraphicsQuality(profile, detail, current.glow, current.room01sRecipe);
}

// Convert the app's resolved public selection into one concrete mGFX quality
// value. Product-specific admissions belong here rather than in platform hosts
// or scene code, keeping Desktop and Quest reconstruction semantics identical.
[[nodiscard]] inline mgfx::RenderQuality resolveRendererQuality(
    const ResolvedGraphicsQuality& graphics) {
    mgfx::RenderQuality renderer = mgfx::RenderQuality::fromTier(graphics.rendererTier);
    // Mobile Medium/High use spatial AA in the existing post pass; Low is the
    // explicit performance fallback without AA or temporal history. On Mobile
    // Medium, 1-tap hardware bilinear `sampler2DShadow` PCF (`Hard1Tap`) replaces
    // multi-tap Vogel PCF to save 3 shadow fetches per fragment at 4x MSAA.
    if (graphics.profile == GraphicsProfile::Mobile) {
        renderer.antialiasingFXAA = graphics.detail != GraphicsDetail::Low;
        if (graphics.detail == GraphicsDetail::Medium) {
            renderer.shadowFilterMode = mgfx::ShadowFilterMode::Hard1Tap;
            renderer.shadowMapSize = 768u;
        }
    }
    renderer.bloomEnabled |= graphics.rendererFeatures.bloom;
    renderer.translucentEnabled |= graphics.rendererFeatures.translucency;
    renderer.refractionEnabled = graphics.rendererFeatures.refraction;
    if (renderer.refractionEnabled) {
        // Physical transmission uses the depth-tested translucent pass plus an
        // opaque-scene capture. Never admit the capture without its consumer.
        renderer.translucentEnabled = true;
    }
    // ModeledHalo on Mobile requests the direct-forward graph: MSAA replaces
    // FXAA (High: initial 2x candidate or explicit Direct4; Medium: 2x MSAA;
    // Low keeps its no-AA envelope with 1x).
    // Keep spatial-AA fallback intent if native admission rejects direct.
    if (graphics.profile == GraphicsProfile::Mobile &&
        graphics.glow == GlowMode::ModeledHalo && !renderer.bloomEnabled) {
        const std::uint32_t highSamples =
            graphics.room01sRecipe == Room01sRenderRecipe::Direct4 ? 4u : 2u;
        applyMobileDirectTierPolicy(
            renderer, graphics.detail, highSamples, /*applyMediumShadowTune=*/false);
    }
    return renderer;
}

// App-level receipt describing what the operator/device requested and what
// renderer tier became effective. It is presentation-transport neutral: the
// desktop CLI and the Quest root both publish this shape into session
// provenance, while their compatibility adapters may use different spellings.
struct GraphicsQualityResolution {
    std::string_view requested;
    std::string_view effective;
    bool explicitRequest = false;
    bool downgraded = false;
    bool invalid = false;
    ResolvedGraphicsQuality graphics = resolveGraphicsQuality(
        GraphicsProfile::Mobile, GraphicsDetail::High);
};

[[nodiscard]] inline GraphicsQualityResolution describeGraphicsQuality(
    ResolvedGraphicsQuality graphics) {
    const std::string_view requested =
        graphicsSelectionName(graphics.profile, graphics.detail);
    return {
        .requested = requested,
        .effective = mgfx::qualityTierName(graphics.rendererTier),
        .graphics = graphics,
    };
}

}  // namespace mdojo
