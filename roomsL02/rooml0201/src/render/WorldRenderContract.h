// Independent L02 room: rooml0201. Original room: room02s1.
#pragma once

// Declarative pre-Engine world render contract.
//
// Resolves both `DojoSceneProfile` (CPU/content generation policy) and
// `mgfx::Engine::Config` (GPU execution classes, DirectForward vs HdrComposite,
// MSAA, inline/analytic/textured unlit pipeline families) together in one pure
// decision table BEFORE constructing `mgfx::Engine` or `DojoScene`.
//
// This guarantees that every legacy world (`Room01*`, `Room02s*`, `Forest`) and
// every `Procedural 2B` world (`Room03B` / `procedural2B://...`) agrees on its
// exact renderer capabilities without duplicating room-URI conditionals across
// pre-Engine and post-Engine layers.

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <string_view>

#include "app/GraphicsQualityPolicy.h"
#include "app/Proc2BRoomPolicy.h"
#include "app/SceneAssetSelection.h"
#ifdef MDOJO_HAS_PROC2B
#include "mgfx/procedural2B/Proc2BConfig.h"
#endif
#ifdef MDOJO_HAS_PROC2A
#include "mgfx/procedural2A/Config.h"
#endif
#include "assets/DojoAssetIdentity.h"
#include "mgfx/Engine.h"
#include "mgfx/RenderQuality.h"
#include "render/DojoEnvironment.h"
#include "render/DojoPresentationGeneration.h"
#include "render/procedural/ProceduralDojoRoom.h"
#include "render/procedural/Room02sRecipe.h"

namespace mdojo {

struct WorldRenderContract {
    DojoSceneProfile sceneProfile;
    mgfx::Engine::Config engineConfig;
};

[[nodiscard]] inline bool hasProc2ACompleteRoomBaseGeneration(
    const DojoPresentationGenerationConfig& generation) noexcept {
    return generation.sceneThemePath.empty() && generation.sceneRenderScale == 1.0f &&
           generation.directDitherEnabled &&
           generation.graphics.profile == GraphicsProfile::Mobile &&
           generation.graphics.detail == GraphicsDetail::High &&
           generation.graphics.room01sRecipe == Room01sRenderRecipe::Direct4 &&
           generation.visual.hexGlow && !generation.visual.ledBars &&
           generation.room01sContent == Room01sContent::Reference &&
           generation.room01sGeometry == Room01sGeometry::Imported &&
           !generation.room01sPrototype3;
}

inline DojoSceneProfile& applyProc2ACompleteRoomProfile(
    DojoSceneProfile& profile, bool analyticUnlitFloor) noexcept {
    profile.analyticUnlitFloor = analyticUnlitFloor;
    profile.admitHexGlow = profile.fuseHexGlowIntoDeck = false;
    profile.admitLedBars = profile.admitStarfield = false;
    profile.localGameplayGlowRequired = true;
    return profile;
}

namespace detail {

struct Proc2ACompleteRoomContract {
    bool (*matches)(std::string_view) noexcept;
    std::string (*resolveUri)(std::string_view);
    const char* missingFeatureError;
    const char* envelopeError;
    bool animated = false;
    bool starfield = false;
    bool enforceCounts = false;
    std::uint32_t expectedStars = 0;
    bool analyticUnlitFloor = false;
};

inline constexpr const char* kProc2AContemplativeMissingError =
#ifdef MDOJO_HAS_PROC2A_CONTEMPLATIVE
    nullptr;
#else
    "Room04a1 requires the Procedural 2A contemplative adapter and 2B patterns";
#endif

inline constexpr const char* kRoom04x1MissingError =
#ifndef MDOJO_HAS_PROC2A
    "Room04x1 requires MGFX_ENABLE_PROC2A=ON";
#elif !MGFX_PROC2A_ANIMATION
    "Room04x1 requires MGFX_PROC2A_ANIMATION=ON";
#else
    nullptr;
#endif

inline constexpr const char* kRoom03s2MissingError =
#ifndef MDOJO_HAS_PROC2A
    "Room03s2 requires MGFX_ENABLE_PROC2A=ON";
#elif !MGFX_PROC2A_BRANCH || !MGFX_PROC2A_BOTANY
    "Room03s2 requires MGFX_PROC2A_BRANCH and MGFX_PROC2A_BOTANY=ON";
#else
    nullptr;
#endif

inline constexpr const char* kRoom03x2MissingError =
#ifndef MDOJO_HAS_PROC2A
    "Room03x2 requires MGFX_ENABLE_PROC2A=ON";
#elif !MGFX_PROC2A_BOTANY
    "Room03x2 requires MGFX_PROC2A_BOTANY=ON";
#else
    nullptr;
#endif

inline constexpr const char* kRoom03xMissingError =
#ifndef MDOJO_HAS_PROC2A
    "Room03x requires MGFX_ENABLE_PROC2A=ON";
#elif !MGFX_PROC2A_BOTANY
    "Room03x requires MGFX_PROC2A_BOTANY=ON";
#else
    nullptr;
#endif

inline constexpr const char* kRoom03mMissingError =
#ifndef MDOJO_HAS_PROC2A
    "Room03m requires MGFX_ENABLE_PROC2A=ON";
#elif !MGFX_PROC2A_ANIMATION
    "Room03m requires MGFX_PROC2A_ANIMATION=ON";
#else
    nullptr;
#endif

inline constexpr std::array<Proc2ACompleteRoomContract, 6> kProc2ACompleteRoomContracts{{
    {&isRoom04a1, &resolveRoom04a1, kProc2AContemplativeMissingError,
     "Room04a1 requires fixed Mobile High Direct4 static content with zero stars and nebulae",
     false, false, true, 0, false},
    {&isRoom04x1, &resolveRoom04x1, kRoom04x1MissingError,
     "Room04x1 requires Mobile High Direct4, animated stars, themes off and unit scene scale",
     true, true, true, static_cast<std::uint32_t>(kRoom04x1StarCount), false},
    {&isRoom03s2, &resolveRoom03s2, kRoom03s2MissingError,
     "Room03s2 requires Mobile High Direct4, static architecture, themes off and unit scene scale",
     false, false, true, 0, true},
    {&isRoom03x2, &resolveRoom03x2, kRoom03x2MissingError,
     "Room03x2 requires Mobile High Direct4, static architecture, themes off and unit scene scale",
     false, false, false, 0, false},
    {&isRoom03x, &resolveRoom03x, kRoom03xMissingError,
     "Room03x requires Mobile High Direct4, static architecture, themes off and unit scene scale",
     false, false, false, 0, false},
    {&isRoom03m, &resolveRoom03m, kRoom03mMissingError,
     "Room03m requires Mobile High Direct4, static architecture, themes off and unit scene scale",
     false, false, false, 0, false},
}};

}  // namespace detail

[[nodiscard]] inline DojoSceneProfile resolveWorldSceneProfile(
    const DojoPresentationGenerationConfig& generation) {
    DojoSceneProfile profile = generation.graphics.scene;

    if (const auto* modern2B = findProc2BModernRoomByUri(generation.roomAssetPath)) {
        (void)modern2B->resolveCanonicalUri(generation.roomAssetPath);
#ifndef MDOJO_HAS_PROC2B
        throw std::invalid_argument(modern2B->missingAdapterContractError);
#else
#if !MGFX_HAS_PROC2B_PATTERNS || !MGFX_HAS_PROC2B_SURFACES || !MGFX_HAS_PROC2B_GEOMETRY || !MGFX_HAS_PROC2B_WORLD_ZEN_DOJO
        if (modern2B->requiresFlowModules)
            throw std::invalid_argument("Flow rooms require Procedural 2B patterns, surfaces, geometry and zen dojo modules");
#endif
#endif
    }
    if (isProcedural2BFamilyUri(generation.roomAssetPath)) {
        // The mGFX library can be enabled without the product rooms adapter.
#ifndef MDOJO_HAS_PROC2B
        throw std::invalid_argument("Procedural 2B rooms require the enabled Procedural 2B app rooms adapter");
#endif
        // Procedural 2B (`Room03B` / `Room03B2` / `Room04B*`) owns its complete
        // architectural shell, deck, courtyard, botanical assets, and living guides
        // directly inside `mGFX::procedural2B`, supporting both Mobile High
        // (`Med` tier DirectForward 4x MSAA) and Desktop High (`High` tier
        // HdrComposite Stage-3 PBR).
        profile.admitHexGlow = true;
        profile.fuseHexGlowIntoDeck = false;
        profile.admitLedBars = false;
        profile.admitStarfield = false;
        profile.analyticUnlitFloor = false;
        profile.localGameplayGlowRequired =
            (generation.graphics.profile == GraphicsProfile::Mobile);
        return profile;
    }
    for (const auto& contract : detail::kProc2ACompleteRoomContracts) {
        if (!contract.matches(generation.roomAssetPath)) continue;
        (void)contract.resolveUri(generation.roomAssetPath);
        if (contract.missingFeatureError != nullptr) {
            throw std::invalid_argument(contract.missingFeatureError);
        }
        const bool countsMatch = !contract.enforceCounts ||
            (generation.visual.starCount == contract.expectedStars &&
             generation.visual.nebulaCount == 0);
        if (!hasProc2ACompleteRoomBaseGeneration(generation) ||
            generation.visual.animated != contract.animated ||
            generation.visual.starfield != contract.starfield ||
            !countsMatch) {
            throw std::invalid_argument(contract.envelopeError);
        }
        return applyProc2ACompleteRoomProfile(profile, contract.analyticUnlitFloor);
    }
    if (isRoom03a(generation.roomAssetPath)) {
        (void)resolveRoom03a(generation.roomAssetPath);
#ifndef MDOJO_HAS_PROC2A
        throw std::invalid_argument("Room03a requires MGFX_ENABLE_PROC2A=ON");
#endif
        if (!generation.sceneThemePath.empty() || generation.sceneRenderScale != 1.0f ||
            generation.graphics.profile != GraphicsProfile::Mobile ||
            generation.graphics.detail != GraphicsDetail::High ||
            generation.graphics.room01sRecipe != Room01sRenderRecipe::Direct4 ||
            !generation.visual.hexGlow || generation.visual.animated ||
            generation.room01sContent != Room01sContent::Reference ||
            generation.room01sGeometry != Room01sGeometry::Imported || generation.room01sPrototype3)
            throw std::invalid_argument("Room03a requires Mobile High Direct4, guides, static architecture, themes off and unit scene scale");
        profile.deck.areaHalfX = 7.5f;
        profile.deck.areaHalfZ = 10.5f;
        profile.analyticUnlitFloor = true;
        profile.admitHexGlow = true;
        profile.fuseHexGlowIntoDeck = false;
        profile.admitLedBars = profile.admitStarfield = false;
        profile.localGameplayGlowRequired = true;
        return profile;
    }
    if (procedural::isRoomL0201Family(generation.roomAssetPath)) {
        const auto effectiveRecipe =
            generation.graphics.room01sRecipe == Room01sRenderRecipe::Auto
                ? (procedural::isRoom02s2(generation.roomAssetPath)
                       ? Room01sRenderRecipe::Direct4
                       : Room01sRenderRecipe::Direct2)
                : generation.graphics.room01sRecipe;
        if (generation.graphics.profile != GraphicsProfile::Mobile ||
            generation.graphics.detail != GraphicsDetail::High ||
            effectiveRecipe != (procedural::isRoom02s2(generation.roomAssetPath)
                ? Room01sRenderRecipe::Direct4 : Room01sRenderRecipe::Direct2) ||
            generation.room01sContent != Room01sContent::Reference ||
            generation.room01sGeometry != Room01sGeometry::Imported ||
            generation.room01sPrototype3 || !generation.sceneThemePath.empty() ||
            generation.sceneRenderScale != 1.0f || !generation.visual.hexGlow ||
            generation.visual.animated) {
            throw std::invalid_argument(
                "RoomL0201 requires its fixed procedural Mobile High render recipe, guides and unit scale");
        }
        // The generator omits its deck; this single shared plane must cover
        // the resolved seeded envelope, including its longitudinal offset.
        const auto room = procedural::parseProceduralDojoUri(generation.roomAssetPath);
        profile.deck.areaHalfX = room.halfWidth + 0.5f;
        const float floorZ = dojoHexFloorPlacement()[3].z;
        profile.deck.areaHalfZ = std::max(std::abs(room.minZ() - floorZ),
                                          std::abs(room.maxZ() - floorZ)) + 0.5f;
        profile.analyticUnlitFloor = true;
        profile.admitHexGlow = true;
        profile.fuseHexGlowIntoDeck = false;
        profile.admitLedBars = profile.admitStarfield = false;
        profile.localGameplayGlowRequired = true;
        return profile;
    }
    profile.room01sPrototype3 = generation.room01sPrototype3;
    if (generation.room01sPrototype3 &&
        (!dojoRoomIsRoom01s(generation.roomAssetPath) ||
         generation.room01sContent != Room01sContent::Lean ||
         generation.room01sGeometry != Room01sGeometry::Imported ||
         generation.graphics.profile != GraphicsProfile::Mobile ||
         generation.graphics.detail != GraphicsDetail::High ||
         (generation.graphics.room01sRecipe != Room01sRenderRecipe::Direct2 &&
          generation.graphics.room01sRecipe != Room01sRenderRecipe::Direct4) ||
         !generation.sceneThemePath.empty() || generation.sceneRenderScale != 1.0f)) {
        throw std::invalid_argument(
            "room01s3 requires imported current Room01s Lean, Mobile High, direct2/direct4, themes off and unit scene scale");
    }
    profile.room01sGeometry = generation.room01sGeometry;
    switch (generation.room01sGeometry) {
        case Room01sGeometry::Imported:
            break;
        case Room01sGeometry::ShellV1:
            if (!dojoRoomIsRoom01s(generation.roomAssetPath) ||
                generation.room01sContent != Room01sContent::Lean ||
                generation.graphics.profile != GraphicsProfile::Mobile ||
                generation.graphics.detail != GraphicsDetail::High ||
                (generation.graphics.room01sRecipe != Room01sRenderRecipe::Direct2 &&
                 generation.graphics.room01sRecipe != Room01sRenderRecipe::Direct4) ||
                !generation.sceneThemePath.empty() || generation.sceneRenderScale != 1.0f ||
                !generation.visual.hexGlow || generation.visual.animated) {
                throw std::invalid_argument(
                    "shell-v1 requires Room01s lean, Mobile High, direct2/direct4, "
                    "themes off, unit scene scale, guides on and static architecture");
            }
            // The authored shell owns floor, guides and fixtures. Resolve this
            // before constructing Engine/Scene, including every replacement.
            profile.admitHexGlow = true;
            profile.fuseHexGlowIntoDeck = false;
            profile.admitLedBars = false;
            profile.admitStarfield = false;
            break;
        default:
            throw std::invalid_argument("invalid Room01s geometry selection");
    }
    if (!generation.directDitherEnabled &&
        (!dojoRoomIsRoom01s(generation.roomAssetPath) ||
         generation.graphics.profile != GraphicsProfile::Mobile ||
         generation.graphics.detail != GraphicsDetail::High ||
         (generation.graphics.room01sRecipe != Room01sRenderRecipe::Direct2 &&
          generation.graphics.room01sRecipe != Room01sRenderRecipe::Direct4) ||
         !generation.sceneThemePath.empty() || generation.sceneRenderScale != 1.0f)) {
        // Admission precedes Engine/native resource construction, including
        // every replacement and reconstruction of either content variant.
        throw std::invalid_argument(
            "Room01s dither-off diagnostic requires built-in room01s, Mobile High, "
            "explicit direct2/direct4, themes off and scene scale 1");
    }
    // Always derive from the retained request, including quality replacement
    // and device reconstruction; never mutate/reduce the public graphics input.
    profile.room01sContent = generation.room01sContent;
    profile.localGameplayGlowRequired = false;
    switch (generation.room01sContent) {
        case Room01sContent::Reference:
            return profile;
        case Room01sContent::Lean8:
        case Room01sContent::Lean:
            if (!dojoRoomIsRoom01s(generation.roomAssetPath) ||
                generation.graphics.profile != GraphicsProfile::Mobile ||
                generation.graphics.detail != GraphicsDetail::High ||
                !generation.sceneThemePath.empty() || generation.sceneRenderScale != 1.0f) {
                throw std::invalid_argument(
                    "Room01s lean content requires built-in room01s, Mobile High, themes off and scene scale 1");
            }
            // visual.hexGlow now requests the four opaque floor guides. Neither
            // the full-floor emissive mask nor the translucent overlay is built.
            profile.fuseHexGlowIntoDeck = false;
            profile.localGameplayGlowRequired = true;
            return profile;
    }
    throw std::invalid_argument("invalid Room01s content selection");
}

[[nodiscard]] inline mgfx::Engine::Config resolveWorldEngineConfig(
    const DojoPresentationGenerationConfig& generation) {
    const bool proc2B = isProcedural2BFamilyUri(generation.roomAssetPath);
    const bool proc2A = isProcedural2AFamilyUri(generation.roomAssetPath);
    
    
    const bool proc2AAnalyticFloor =
        isRoom03a(generation.roomAssetPath) || isRoom03s2(generation.roomAssetPath);
    if (generation.graphics.room01sRecipe != Room01sRenderRecipe::Auto &&
        !dojoRoomIsRoom01s(generation.roomAssetPath) &&
        !procedural::isRoomL0201Family(generation.roomAssetPath) &&
        !isProceduralRoomRoute(generation.roomAssetPath)) {
        throw std::invalid_argument(
            "explicit Room01s render recipes require the built-in room01s asset");
    }
    mgfx::Engine::Config config{};
    
    config.quality = resolveRendererQuality(generation.graphics);
    // Required local target/saber cues remain readable even in the Basic debug
    // envelope. This capability belongs only to the new static family.
    
    config.sceneRenderScale = generation.sceneRenderScale;
    // This product generation exposes runFrame only. WSI therefore promises
    // one whole output; OpenXR supplies its own independent-eye layout.
    config.desktopOutputLayout = mgfx::PresentationOutputLayout::SingleView;

    const bool room02 = procedural::isRoomL0201Family(generation.roomAssetPath);
    const bool proc2BMobile = proc2B && (generation.graphics.profile == GraphicsProfile::Mobile);
    
    const bool proc2BMobileDirect =
        proc2BMobile && generation.graphics.room01sRecipe != Room01sRenderRecipe::CompositeFxaa;

    // Preserve original Room 01 and other rooms even when their existing halo
    // selection requests direct. The explicit room families below opt into
    // DirectForward; Desktop Procedural 2B retains HdrComposite Stage-3 PBR.
    config.enableDirectForward =
        dojoRoomIsRoom01s(generation.roomAssetPath) || room02 || proc2A || proc2BMobileDirect;
    config.inlineUnlitMaterials =
        generation.room01sPrototype3 || room02 || proc2A || proc2BMobileDirect;
    config.analyticUnlitGuides =
        generation.room01sPrototype3 || room02 || proc2AAnalyticFloor || proc2BMobileDirect;
    config.texturedUnlitMaterials =
        procedural::isRoom02s2(generation.roomAssetPath) || proc2A || proc2BMobileDirect;

    if (procedural::isRoom02s2(generation.roomAssetPath) &&
        generation.graphics.profile == GraphicsProfile::Mobile &&
        generation.graphics.detail == GraphicsDetail::High &&
        generation.graphics.room01sRecipe == Room01sRenderRecipe::Auto) {
        config.quality.directForwardSamples = 4u;
    }

    if (proc2BMobileDirect) {
        config.quality.bloomEnabled = false;
        const std::uint32_t highSamples =
            generation.graphics.room01sRecipe == Room01sRenderRecipe::Direct2 ? 2u : 4u;
        applyMobileDirectTierPolicy(
            config.quality, generation.graphics.detail, highSamples,
            /*applyMediumShadowTune=*/true);
    }

    

    config.maxDrawItemsPerFrame = generation.graphics.content.maxDrawItemsPerFrame;
    config.maxCullingDrawsPerFrame =
        proc2BMobileDirect ? 0u : generation.graphics.content.maxCullingDrawsPerFrame;
    config.meshAmbientProbe = generation.meshAmbientProbe;
    config.environmentIblPayload = generation.environmentIblPayload;
    config.postProcess.autoExposureEnabled = false;
    config.postProcess.directDitherEnabled = generation.directDitherEnabled;
    config.postProcess.exposure = generation.visualProfile.exposure;
    if (generation.graphics.profile == GraphicsProfile::Mobile) {
        config.postProcess.fxaaEdgeThreshold = 0.125f;
        config.postProcess.fxaaEdgeThresholdMin = 0.0312f;
        config.postProcess.fxaaSubpix = 1.0f;
    }
    if (generation.hudEnabled && !generation.hudFontPath.empty()) {
        config.text.fontPath = generation.hudFontPath.c_str();
        config.text.fontPixelHeight = generation.hudFontPixelHeight;
    } else {
        config.text.enabled = false;
    }
    
    return config;
}

[[nodiscard]] inline WorldRenderContract resolveWorldRenderContract(
    const DojoPresentationGenerationConfig& generation) {
    WorldRenderContract contract{
        .sceneProfile = resolveWorldSceneProfile(generation),
        .engineConfig = resolveWorldEngineConfig(generation),
    };
    return contract;
}

} // namespace mdojo
