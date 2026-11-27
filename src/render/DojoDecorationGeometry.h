#pragma once

// Deterministic CPU-only presentation enrichment for the dojo room.
//
// This is deliberately not a generic procedural-architecture framework. The
// product owns a small reviewed set of peripheral room anchors and emits an
// ordinary scene::Scene that follows the same adoption path as imported and
// procedural room surfaces. Graphics quality supplies hard construction-time
// ceilings; saturation yields a stable prefix rather than runtime adaptation.

#include <cstddef>
#include <cstdint>
#include <string>

#include "assets/style/SourceAnchor.h"
#include "assets/style/SurfaceTheme.h"
#include "mgfx/scene/Scene.h"
#include "render/DojoSceneLayout.h"
#include "render/DojoSceneProfile.h"

namespace mdojo {

struct DojoDecorationBuildReport {
    std::size_t candidateInstances = 0;
    std::size_t admittedInstances = 0;
    std::size_t crystalInstances = 0;
    std::size_t structuralRibInstances = 0;
    std::size_t structuralBracketInstances = 0;
    std::size_t crystalTrianglesPerInstance = 0;
    std::size_t structuralTrianglesPerInstance = 0;
    std::size_t structuralStations = 0;
    std::size_t crystalAnchors = 0;
    std::uint32_t crystalRadialSides = 0;
    bool chamferedStructuralGeometry = false;
    bool usedSourceCrystalAnchors = false;
    std::string sourceAnchorSelectionSha256;
    std::string generatorId;
    std::uint32_t generatorVersion = 0;
    std::string generatorConfigSha256;
    std::size_t submittedTriangles = 0;
    std::size_t addedBatches = 0;
    std::size_t transmissiveInstances = 0;
    bool truncatedByInstanceBudget = false;
    bool truncatedByTriangleBudget = false;
    bool truncatedByBatchBudget = false;
    bool rejectedByBatchBudget = false;
};

struct DojoDecorationScene {
    mgfx::scene::Scene scene;
    DojoDecorationBuildReport report;
};

// Shared production geometry for runtime construction and CPU mount-fit checks.
// Keep the actual indexed silhouette authoritative in one place.
[[nodiscard]] mgfx::scene::MeshData buildDojoCrystalShardMesh(std::uint32_t radialSides);

// Bounded product-owned room enrichment, placed only at reviewed peripheral
// anchors from the trusted room envelope. Structural wood ribs / bronze
// brackets and opaque crystal shards each remain one instanced SceneObject; the
// adoption boundary can therefore compact them into persistent static batches.
// An admitted Desktop-High optical slice promotes only a few distributed hero
// shards into individual objects so per-view translucent sorting remains correct.
// This is intentionally a finite dojo composition, not a procedural-architecture
// framework or runtime scene registry.
[[nodiscard]] DojoDecorationScene buildDojoDecorationScene(
    const DojoRoomEnvelope& envelope,
    const DojoSceneProfile& profile,
    const style::CrystalClusterDecorationRequest* request = nullptr);

[[nodiscard]] DojoDecorationScene buildDojoDecorationScene(
    const DojoRoomEnvelope& envelope,
    const DojoSceneProfile& profile,
    const style::SourceAnchorSet& sourceAnchors,
    const mgfx::math::mat4& sourcePlacement,
    const style::CrystalClusterDecorationRequest* request = nullptr,
    bool allowProceduralAnchors = false);

}  // namespace mdojo
