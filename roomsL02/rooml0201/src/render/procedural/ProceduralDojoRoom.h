// Independent L01 room: rooml0201. Original room: room02s1.
#pragma once

// ============================================================================
// ProceduralDojoRoom.h — Part 1: Modular Seeded Room01 Synthesis
// ----------------------------------------------------------------------------
// Synthesizes a complete sci-fi Dojo Room environment in C++23 code (without
// external GLB assets) inspired by the 8-primitive, 333-component architecture
// of `assets/gltf/room01-complete.glb`:
//   1. HullBaySubPart          — Outer bay walls, recessed panels & sloped roof
//   2. PortalArchStationSubPart— Cantilevered transverse arches & twin flanges
//   3. LouverGrilleSubPart     — Stacked louver grilles (warm lower / cool upper)
//   4. WallConduitSubPart      — Longitudinal wall conduit rails & clamp collars
//   5. WarningLightSubPart     — Per-bay red warning light tubes & brackets
//   6. EndwallPortalSubPart    — Bulkhead walls, airlock collar & blast doors
//   7. FloorDeckSubPart        — Recessed deck plates, border rails & corner pads
//   8. LuminaireCassetteSubPart— Multi-row overhead ceiling luminaire cassettes
// ============================================================================

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "assets/style/SourceAnchor.h"
#include "mgfx/scene/Scene.h"
#include "render/procedural/ProceduralDojoConfig.h"

namespace mdojo::procedural {

inline constexpr std::string_view kProceduralDojoRoomScheme      = "procedural://rooml0201";
inline constexpr std::string_view kProceduralDojoRoom01Uri       = "procedural://dojo-room01";
inline constexpr std::string_view kProceduralRoom01AltUri        = "procedural://room01";
inline constexpr std::string_view kProceduralZenTempleRoomUri    = "procedural://rooml0201?style=zen-temple&oculus=1";
inline constexpr std::string_view kProceduralBioSanctuaryRoomUri = "procedural://rooml0201?style=bio-sanctuary&oculus=1&density=1.4";
inline constexpr std::string_view kProceduralHangarRoomUri       = "procedural://rooml0201?style=hangar";

// Resolves shorthand procedural room preset aliases (`procedural-zen-temple`,
// `procedural-bio-sanctuary`, `procedural-hangar`, `procedural-room01`) to their
// canonical `procedural://rooml0201?...` URI, or returns `pathOrUri` unchanged.
[[nodiscard]] inline constexpr std::string_view resolveProceduralDojoUriAlias(
    std::string_view pathOrUri) noexcept {
    if (pathOrUri == "procedural-zen-temple" || pathOrUri == "zen-temple") {
        return kProceduralZenTempleRoomUri;
    }
    if (pathOrUri == "procedural-bio-sanctuary" || pathOrUri == "bio-sanctuary") {
        return kProceduralBioSanctuaryRoomUri;
    }
    if (pathOrUri == "procedural-hangar") {
        return kProceduralHangarRoomUri;
    }
    if (pathOrUri == "procedural-room01") {
        return kProceduralDojoRoom01Uri;
    }
    return pathOrUri;
}

struct ProceduralDojoSubPartStats {
    std::size_t hullBayTriangles           = 0;
    std::size_t portalArchTriangles        = 0;
    std::size_t louverGrilleTriangles      = 0;
    std::size_t wallConduitTriangles       = 0;
    std::size_t warningLightTriangles      = 0;
    std::size_t endwallPortalTriangles     = 0;
    std::size_t floorDeckTriangles         = 0;
    std::size_t luminaireCassetteTriangles = 0;
    std::size_t totalVertices              = 0;
    std::size_t totalTriangles             = 0;
    std::size_t shadowCasterTriangles      = 0;
    std::size_t totalMeshChunks            = 0;
    std::size_t emittedCrystalMounts       = 0;
    std::size_t emittedBotanyMounts        = 0;
    std::size_t emittedAlcoveMounts        = 0;
    std::size_t emittedZenBasinMounts      = 0;
    std::size_t emittedConduitVineMounts   = 0;
    std::size_t emittedGeodeMounts         = 0;
    std::size_t emittedToriiLanternMounts  = 0;
    std::size_t emittedCeilingOculi        = 0;
    std::size_t emittedZenBridges          = 0;
    std::size_t emittedTobiIshiStones      = 0;
    std::size_t emittedShimenawaSpans      = 0;
    std::size_t emittedLightCount          = 0;
};

struct ProceduralRoomIrradianceSummary {
    mgfx::math::vec3 zenithIrradiance{0.32f, 0.38f, 0.48f};
    mgfx::math::vec3 horizonIrradiance{0.24f, 0.28f, 0.34f};
    mgfx::math::vec3 groundIrradiance{0.10f, 0.12f, 0.15f};
    float totalOverheadLuminance = 0.0f;
    float totalAccentLuminance   = 0.0f;
};

struct ProceduralDojoRoomBuildResult {
    mgfx::scene::Scene scene;
    style::SourceAnchorSet sourceAnchors;
    DojoRoomEnvelope envelope;
    ProceduralDojoConfig config;
    ProceduralDojoSubPartStats stats;
    ProceduralRoomIrradianceSummary irradiance;
};

// Detects whether an asset path or URI refers to the procedural dojo room
// (`procedural://rooml0201`, `procedural://dojo-room01?...`, or `procedural://room01?...`).
[[nodiscard]] inline constexpr bool isProceduralDojoRoomUri(std::string_view uri) noexcept {
    const std::string_view resolved = resolveProceduralDojoUriAlias(uri);
    const std::string_view identity = resolved.substr(0, resolved.find('?'));
    return identity == kProceduralDojoRoomScheme || identity == kProceduralDojoRoom01Uri ||
           identity == kProceduralRoom01AltUri;
}

// Parses a procedural dojo URI, supporting master seed and sub-part seed overrides:
//   "procedural://dojo-room01"
//   "procedural://dojo-room01?seed=1337"
//   "procedural://dojo-room01?seed=cyber-hangar-42&archSeed=7&louverSeed=19&mode=lean"
//   "procedural://rooml0201?style=zen-temple&accentEmission=0.5"
//   "procedural://rooml0201?vestibule=1&vestibuleDepth=2.5" (meters, 0.3–3.0)
//   "procedural://rooml0201?perf=high&decorLights=1" (decoration cap, tier-bounded)
//   "procedural://rooml0201?perf=high&decorPasses=1" (base decoration layer only)
//   "procedural://rooml0201?perf=high&decorPasses=0" (room only; no optional decorations)
//   "procedural://rooml0201?crystalDensity=0.25&planterDensity=0.75" (primary mounts, fractions 0..1)
//   "procedural://rooml0201?decorationSeed=42&placementSeed=lotus-7" (same prototypes, varied instances)
// Hero alcoves, Zen basins, vines, geodes and lanterns keep their own existing policy.
[[nodiscard]] ProceduralDojoConfig parseProceduralDojoUri(std::string_view uri);

// Synthesizes the complete 8-sub-part procedural Room01 together with its
// resolved `style::SourceAnchorSet` (`crystal.mount` and `botany.mount`),
// `DojoRoomEnvelope`, and per-sub-part triangle telemetry.
[[nodiscard]] ProceduralDojoRoomBuildResult buildProceduralDojoRoomResult(
    const ProceduralDojoConfig& config = {});

// Convenience wrapper returning the `mgfx::scene::Scene` directly.
[[nodiscard]] mgfx::scene::Scene buildProceduralDojoRoom(
    const ProceduralDojoConfig& config = {});

}  // namespace mdojo::procedural
