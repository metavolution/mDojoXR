#pragma once

// Cold artifact serialization only; keep JSON and strings out of the value type.
#include <nlohmann/json.hpp>
#include "mgfx/core/Sha256.h"
#include "render/Room01sVisualIdentity.h"

namespace mdojo {

inline nlohmann::json room01sVisualStampJson(const Room01sVisualStamp& stamp) {
    const auto& r = stamp.recipe;
    nlohmann::json stampJson = {{"schema", "room01s-visual-recipe-v1"},
        {"deviceGeneration", stamp.deviceGeneration}, {"renderer", stamp.renderer},
        {"recipe", {{"authoringRevision", r.authoringRevision},
            {"targetGlowRevision", r.targetGlowRevision}, {"saberGlowRevision", r.saberGlowRevision},
            {"fusedHexGlow", r.fusedHexGlow}, {"hexGlowOverlay", r.hexGlowOverlay},
            {"ledBars", r.ledBars}, {"roomShell", r.roomShell},
            {"decorations", r.decorations}, {"starfield", r.starfield}, {"animated", r.animated},
            {"saberTrailEligible", r.saberTrailEligible},
            {"reducedMeleeEmission", r.reducedMeleeEmission}, {"meleePaletteBloom", r.meleePaletteBloom},
            {"admittedStarCount", r.admittedStarCount}, {"admittedNebulaCount", r.admittedNebulaCount},
            {"bladeRadialSegments", r.bladeRadialSegments},
            {"sphereMeridians", r.sphereMeridians}, {"sphereParallels", r.sphereParallels}}}};
    if (r.geometry == Room01sGeometry::ShellV1) {
        // A new cohort, not Lean8 or a permissive extension of its comparer.
        stampJson["schema"] = "room01s-visual-recipe-v3";
        auto& recipe = stampJson["recipe"];
        recipe["geometry"] = {{"selection", room01sGeometryName(r.geometry)},
            {"revision", r.shellGeometry.revision},
            {"meshCount", r.shellGeometry.meshCount},
            {"vertexCount", r.shellGeometry.vertexCount},
            {"triangleCount", r.shellGeometry.triangleCount},
            {"materialCount", r.shellGeometry.materialCount},
            {"preparedGeometrySha256", mgfx::core::sha256DigestHex(r.shellGeometry.preparedGeometrySha256)},
            {"ownsFloor", true}, {"ownsFixtures", true}};
        recipe["floorGuideCount"] = r.floorGuideCount;
        recipe["floorUnlit"] = r.floorUnlit;
        return stampJson;
    }
    // Reference keeps exactly the existing v1 shape. A separate schema prevents
    // a lean candidate from being silently projected into a reference comparison.
    if (isRoom01sLean(r.content)) {
        stampJson["schema"] = "room01s-visual-recipe-v2";
        auto& recipe = stampJson["recipe"];
        recipe["content"] = room01sContentName(r.content);
        recipe["contentRevision"] = r.contentRevision;
        recipe["floorGuideCount"] = r.floorGuideCount;
        recipe["roomMaterialCount"] = r.roomMaterialCount;
        recipe["spatialPartitionRevision"] = r.spatialPartitionRevision;
        recipe["spatialPartitionMeshCount"] = r.spatialPartitionMeshCount;
        recipe["spatialPartitionChunkCount"] = r.spatialPartitionChunkCount;
        recipe["floorUnlit"] = r.floorUnlit;
    }
    return stampJson;
}

} // namespace mdojo
