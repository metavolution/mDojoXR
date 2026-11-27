#pragma once

// Orthogonal Two-Axis Quality & Budget Matrix (`FeatureDensity` x `PerformanceTier`).
//
// Focuses engineering & visual polish on the two production targets:
//   - `PerformanceTier::Med` : Quest 3 Mobile High (72/90 Hz `DirectForward` 4x MSAA,
//                              selective 3-class TexturedUnlit + CorePbr + bounded
//                              hero ExtendedPbr, sculptural vertex-baked GI/AO).
//   - `PerformanceTier::High`: Desktop High / Showcase (`HdrComposite` Stage-3
//                              Clustered PBR, 100% CorePbr + ExtendedPbr, full
//                              MRO/normal maps, dynamic clustered punctual lights).
// (`PerformanceTier::Low` is a trivial 0.5x test scalar stub.)

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include "mgfx/procedural2B/core/Proc2BTypes.h"

namespace mgfx::procedural2B {

struct ResolvedProc2BBudget {
    PerformanceTier tier = PerformanceTier::Med;
    float clampedDensity = 1.0f; // clamped to [0.1f, 2.0f]
    bool mobileMediumGeometry = false; // true on Quest `mobile-medium` (keeps High CorePbr + shadows while bounding sub-pixel tessellation)

    [[nodiscard]] constexpr bool highTessellation() const noexcept {
        return tier == PerformanceTier::High && !mobileMediumGeometry;
    }

    // Geometry & Draw Submission Envelopes
    std::uint32_t maxTriangles = 110'000u;
    std::uint32_t maxDrawBatches = 96u;
    std::uint32_t trianglesPerMeshChunk = 768u;
    std::uint32_t splineRadialSegmentsPrimary = 10u;
    std::uint32_t splineRadialSegmentsTwig = 5u;

    // Texture & Pattern Solver Envelopes
    std::size_t maxTextureBytes = 20ull * 1024ull * 1024ull; // 20 MiB on Med, 96 MiB on High
    std::uint32_t baseTileResolution = 256u;                 // 256 on Med, 512 on High
    std::uint32_t heroTileResolution = 512u;                 // 512 on Med, 1024 on High
    std::uint32_t reactionDiffusionGridSize = 96u;           // 96x96 on Med, 160x160 on High
    std::uint32_t reactionDiffusionSteps = 120u;
    std::uint32_t maxSpaceColonizationAttractors = 240u;

    // Material Execution-Class & Lighting Policy
    bool selectiveUnlitArchitecture = true;    // true on Med (TexturedUnlit walls + sculptural GI), false on High (CorePbr)
    bool bakeSculpturalVertexLighting = true;  // baked hemisphere GI + contact AO + emissive bounce
    std::uint32_t maxExtendedPbrMaterials = 4u;
    bool emitClusteredPunctualLights = false;  // false on Med (zero per-fragment light loop), true on High (Stage-3 clustered)
    std::uint32_t maxPunctualLights = 0u;
};

[[nodiscard]] inline ResolvedProc2BBudget resolveQualityBudget(
    PerformanceTier tier,
    float requestedFeatureDensity = 1.0f) noexcept {
    const float rho = std::isfinite(requestedFeatureDensity)
        ? std::clamp(requestedFeatureDensity, 0.1f, 2.0f)
        : 1.0f;
    // Gentle sub-linear geometry scaling so rho=2.0 doubles perceived richness
    // via instancing while keeping vertex memory strictly bounded.
    const float geomScale = 0.55f + 0.45f * rho;

    ResolvedProc2BBudget b{};
    b.tier = tier;
    b.clampedDensity = rho;

    switch (tier) {
        case PerformanceTier::High: {
            b.maxTriangles = static_cast<std::uint32_t>(std::round(420'000.0f * geomScale));
            b.maxDrawBatches = 256u;
            b.trianglesPerMeshChunk = 1024u;
            b.splineRadialSegmentsPrimary = 14u;
            b.splineRadialSegmentsTwig = 7u;
            b.maxTextureBytes = 96ull * 1024ull * 1024ull;
            b.baseTileResolution = 512u;
            b.heroTileResolution = 512u;
            b.reactionDiffusionGridSize = 128u;
            b.reactionDiffusionSteps = 160u;
            b.maxSpaceColonizationAttractors =
                static_cast<std::uint32_t>(std::round(420.0f * geomScale));
            b.selectiveUnlitArchitecture = false; // 100% CorePbr + ExtendedPbr
            b.bakeSculpturalVertexLighting = true; // Subtle contact AO + bounce enriches Stage-3 IBL
            b.maxExtendedPbrMaterials = 24u;
            b.emitClusteredPunctualLights = true;
            b.maxPunctualLights = static_cast<std::uint32_t>(std::clamp(
                std::round(16.0f * geomScale), 4.0f, 32.0f));
            break;
        }
        case PerformanceTier::Med: {
            b.maxTriangles = static_cast<std::uint32_t>(std::round(110'000.0f * geomScale));
            b.maxDrawBatches = 96u;
            b.trianglesPerMeshChunk = 768u;
            b.splineRadialSegmentsPrimary = 9u;
            b.splineRadialSegmentsTwig = 5u;
            b.maxTextureBytes = 24ull * 1024ull * 1024ull;
            b.baseTileResolution = 256u;
            b.heroTileResolution = 256u;
            b.reactionDiffusionGridSize = 96u;
            b.reactionDiffusionSteps = 110u;
            b.maxSpaceColonizationAttractors =
                static_cast<std::uint32_t>(std::round(220.0f * geomScale));
            b.selectiveUnlitArchitecture = true; // 3-class TexturedUnlit + CorePbr + hero ExtendedPbr
            b.bakeSculpturalVertexLighting = true;
            b.maxExtendedPbrMaterials = 5u;
            b.emitClusteredPunctualLights = false;
            b.maxPunctualLights = 0u;
            break;
        }
        case PerformanceTier::Low: {
            // Minimal 0.5x test scalar stub.
            b = resolveQualityBudget(PerformanceTier::Med, rho * 0.5f);
            b.tier = PerformanceTier::Low;
            b.clampedDensity = rho;
            b.maxTriangles = std::max(16'000u, b.maxTriangles / 2u);
            b.baseTileResolution = 128u;
            b.heroTileResolution = 128u;
            b.reactionDiffusionGridSize = 64u;
            b.reactionDiffusionSteps = 60u;
            b.maxExtendedPbrMaterials = 0u;
            break;
        }
    }
    return b;
}

// Harmonizes a Procedural 2B budget (`PerformanceTier::High` or `Med`) with the
// Quest 3 Adreno 740 `DirectForward` single-pass stereo execution envelope:
//   - `mobile-high` (`mediumDetail = false`, 4x MSAA): activates the 3-class
//     `TexturedUnlit` (sculptural GI + contact AO + linear `.a` emissive backdrop) +
//     `CorePbr` (512px walkable court floor, flight-deck plating, boulders, bonsai,
//     structural frames) + bounded hero `ExtendedPbr` (anisotropic titanium, clearcoat
//     lacquer, iridescent blossoms) architecture while keeping L2-resident 256px
//     backdrop tiles and bounded sub-pixel tessellation for 72/90 Hz stereo binning.
//   - `mobile-medium` (`mediumDetail = true`, 2x MSAA): tightens spline/attractor
//     tessellation slightly further for dense botanical/relief scenes.
inline void applyMobileDirectProc2BBudget(
    ResolvedProc2BBudget& b,
    bool allowSelectiveUnlit = true,
    bool mediumDetail = false) noexcept {
    const float geomScale = 0.55f + 0.45f * b.clampedDensity;
    b.mobileMediumGeometry = true;
    b.selectiveUnlitArchitecture = allowSelectiveUnlit;
    const float triCap = mediumDetail ? 140'000.0f : 165'000.0f;
    b.maxTriangles = std::min(
        b.maxTriangles,
        static_cast<std::uint32_t>(std::round(triCap * geomScale)));
    b.trianglesPerMeshChunk = std::max(b.trianglesPerMeshChunk, 1536u);
    b.splineRadialSegmentsPrimary = std::min(b.splineRadialSegmentsPrimary, mediumDetail ? 8u : 9u);
    b.splineRadialSegmentsTwig = std::min(b.splineRadialSegmentsTwig, mediumDetail ? 4u : 5u);
    const float attractorCap = mediumDetail ? 180.0f : 220.0f;
    b.maxSpaceColonizationAttractors = std::min(
        b.maxSpaceColonizationAttractors,
        static_cast<std::uint32_t>(std::round(attractorCap * geomScale)));
    b.baseTileResolution = std::min(b.baseTileResolution, 256u);
    b.heroTileResolution = std::min(b.heroTileResolution, 512u);
    b.reactionDiffusionGridSize = std::min(b.reactionDiffusionGridSize, 96u);
    b.reactionDiffusionSteps = std::min(b.reactionDiffusionSteps, 110u);
    b.maxExtendedPbrMaterials = std::min(b.maxExtendedPbrMaterials, 6u);
    b.emitClusteredPunctualLights = false;
    b.maxPunctualLights = 0u;
}

inline void applyMobileMediumProc2BBudget(
    ResolvedProc2BBudget& b,
    bool allowSelectiveUnlit = true) noexcept {
    applyMobileDirectProc2BBudget(b, allowSelectiveUnlit, /*mediumDetail=*/true);
}

} // namespace mgfx::procedural2B
