#pragma once

// Product-owned, CPU-only semantic placement for dojo presentation enrichment.
//
// This component deliberately stops before mesh/material construction. It owns
// reviewed anchor/station identities, deterministic quality-prefix selection,
// and stable per-anchor transform generation. DojoDecorationGeometry consumes
// the resulting value object and emits an ordinary scene::Scene; mGFX never
// learns what a rib, bracket, crystal, or dojo anchor means.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "assets/style/SourceAnchor.h"
#include "assets/style/SurfaceTheme.h"
#include "mgfx/math/Types.h"
#include "render/DojoSceneLayout.h"
#include "render/DojoSceneProfile.h"

namespace mdojo {

struct DojoCrystalPlacement {
    std::uint32_t anchorId = 0;
    std::uint32_t shardIndex = 0;
    bool primaryAtAnchor = false;
    mgfx::math::mat4 transform = mgfx::math::mat4(1.0f);
};

struct DojoDecorationLayout {
    std::vector<mgfx::math::mat4> woodRibTransforms;
    std::vector<mgfx::math::mat4> bronzeBracketTransforms;
    std::vector<DojoCrystalPlacement> crystalPlacements;

    std::size_t structuralStations = 0;
    std::size_t crystalAnchors = 0;
    std::uint32_t shardsPerAnchor = 0; // resolved ceiling; authored counts may vary by anchor
    std::uint32_t crystalRadialSides = 4;
    bool chamferedStructuralGeometry = false;
    bool usedSourceCrystalAnchors = false;
    std::string sourceAnchorSelectionSha256;

    // Presentation provenance for a synthetic source that has no source-file
    // digest. The config hash commits to the resolved layout inputs/anchor ids;
    // the generator version changes whenever placement semantics change.
    std::string generatorId;
    std::uint32_t generatorVersion = 0;
    std::string generatorConfigSha256;
};

[[nodiscard]] DojoDecorationLayout compileDojoDecorationLayout(
    const DojoRoomEnvelope& envelope,
    const DojoSceneProfile& profile,
    const style::CrystalClusterDecorationRequest* request = nullptr);

// Imported-room overload. Exact source-scene anchors are composed through the
// same app-owned placement matrix used to draw the room. Recognized semantic
// anchor families replace only their corresponding authored fallback family;
// an empty/unrecognized set preserves the legacy envelope composition. Explicit
// requests may use the envelope only when the caller owns a procedural fallback;
// imported rooms without admitted mounts must not acquire invented attachments.
[[nodiscard]] DojoDecorationLayout compileDojoDecorationLayout(
    const DojoRoomEnvelope& envelope,
    const DojoSceneProfile& profile,
    const style::SourceAnchorSet& sourceAnchors,
    const mgfx::math::mat4& sourcePlacement,
    const style::CrystalClusterDecorationRequest* request = nullptr,
    bool allowProceduralAnchors = false);

}  // namespace mdojo
