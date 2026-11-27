#pragma once

#include <cstdint>
#include "render/Room01sContent.h"
#include "render/Room01sGeometry.h"

namespace mdojo {

// Authored procedural recipe revisions, not pixel/content hashes. Bump the
// overall revision when shared deck/light/threat/palette authoring changes;
// bump the local revisions when their geometry/projection/color changes.
inline constexpr std::uint32_t kRoom01sVisualAuthoringRevision = 1;
// Revisions 1/2 identify the earlier reference/compact glow. The cut-target
// opacity envelope changes both recipes; keep their new identities distinct.
inline constexpr std::uint32_t kRoom01sTargetGlowRevision = 3;
inline constexpr std::uint32_t kRoom01sSaberGlowRevision = 1;
inline constexpr std::uint32_t kRoom01sCompactTargetGlowRevision = 4;
inline constexpr std::uint32_t kRoom01sCompactSaberGlowRevision = 2;

struct Room01sVisualIdentity {
    Room01sContent content = Room01sContent::Reference;
    Room01sGeometry geometry = Room01sGeometry::Imported;
    Room01sShellGeometryFacts shellGeometry{};
    std::uint32_t contentRevision = 0; // Reference keeps its existing v1 wire identity.
    std::uint32_t floorGuideCount = 0;
    std::uint32_t roomMaterialCount = 0;
    std::uint32_t spatialPartitionRevision = 0;
    std::uint32_t spatialPartitionMeshCount = 0;
    std::uint32_t spatialPartitionChunkCount = 0;
    bool floorUnlit = false; // Lean-only accepted deck fact; absent from Reference v1 JSON.
    std::uint32_t authoringRevision = kRoom01sVisualAuthoringRevision;
    std::uint32_t targetGlowRevision = 0;
    std::uint32_t saberGlowRevision = 0;
    bool fusedHexGlow = false;
    bool hexGlowOverlay = false;
    bool ledBars = false;
    bool roomShell = false;
    bool decorations = false;
    bool starfield = false;
    bool animated = false;
    bool saberTrailEligible = false;
    bool reducedMeleeEmission = false;
    bool meleePaletteBloom = false;
    std::uint32_t admittedStarCount = 0;
    std::uint32_t admittedNebulaCount = 0;
    std::uint32_t bladeRadialSegments = 0;
    std::uint32_t sphereMeridians = 0;
    std::uint32_t sphereParallels = 0;
    bool operator==(const Room01sVisualIdentity&) const = default;
};

// The existing timing renderer ID is unique within its FrameLoop. Include the
// host's device generation so reconstruction cannot alias an old renderer ID.
struct Room01sVisualStamp {
    std::uint64_t deviceGeneration = 0;
    std::uint64_t renderer = 0;
    Room01sVisualIdentity recipe{};
    bool operator==(const Room01sVisualStamp&) const = default;

    [[nodiscard]] bool valid() const noexcept {
        const bool noSpatialPartition = recipe.spatialPartitionRevision == 0 &&
            recipe.spatialPartitionMeshCount == 0 && recipe.spatialPartitionChunkCount == 0;
        const bool completeSpatialPartition =
            recipe.spatialPartitionRevision == kRoom01sSpatialPartitionRevision &&
            recipe.spatialPartitionMeshCount == kRoom01sSpatialPartitionMeshCount &&
            recipe.spatialPartitionChunkCount == kRoom01sSpatialPartitionChunkCount;
        const bool importedContentValid = recipe.content == Room01sContent::Reference
            ? recipe.contentRevision == 0 && recipe.floorGuideCount == 0 &&
                recipe.roomMaterialCount == 0 && !recipe.floorUnlit && noSpatialPartition
            : isRoom01sLean(recipe.content) &&
                recipe.contentRevision == room01sLeanContentRevision(recipe.content) &&
                (recipe.floorGuideCount == 0 ||
                 recipe.floorGuideCount == kRoom01sLeanFloorGuideCount) &&
                (recipe.roomMaterialCount == 0 ||
                 recipe.roomMaterialCount == kRoom01sLeanRoomMaterialCount) &&
                (recipe.roomMaterialCount == 0 ? noSpatialPartition : completeSpatialPartition) &&
                recipe.targetGlowRevision == kRoom01sCompactTargetGlowRevision &&
                recipe.saberGlowRevision == kRoom01sCompactSaberGlowRevision &&
                !recipe.meleePaletteBloom &&
                recipe.floorUnlit &&
                !recipe.fusedHexGlow && !recipe.hexGlowOverlay;
        const bool shellContentValid = recipe.content == Room01sContent::Lean &&
            recipe.contentRevision == 0 && recipe.shellGeometry.valid() &&
            recipe.floorGuideCount == 4 && recipe.floorUnlit &&
            recipe.roomMaterialCount == 0 && noSpatialPartition &&
            recipe.targetGlowRevision == kRoom01sCompactTargetGlowRevision &&
            recipe.saberGlowRevision == kRoom01sCompactSaberGlowRevision &&
            !recipe.fusedHexGlow && !recipe.hexGlowOverlay && !recipe.ledBars &&
            !recipe.roomShell && !recipe.decorations && !recipe.starfield &&
            !recipe.animated && !recipe.meleePaletteBloom;
        const bool contentValid = recipe.geometry == Room01sGeometry::Imported
            ? recipe.shellGeometry == Room01sShellGeometryFacts{} && importedContentValid
            : recipe.geometry == Room01sGeometry::ShellV1 && shellContentValid;
        return deviceGeneration != 0 && renderer != 0 && recipe.authoringRevision != 0 &&
            contentValid &&
            recipe.bladeRadialSegments >= 3 && recipe.sphereMeridians >= 3 &&
            recipe.sphereParallels >= 2 &&
            (recipe.starfield || (recipe.admittedStarCount == 0 && recipe.admittedNebulaCount == 0)) &&
            !(recipe.fusedHexGlow && recipe.hexGlowOverlay);
    }
};

} // namespace mdojo
