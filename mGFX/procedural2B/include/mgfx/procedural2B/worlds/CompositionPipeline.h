#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>
#include "mgfx/core/TaskGraph.h"
#include "mgfx/procedural2B/core/GenerationPolicy.h"
#include "mgfx/procedural2B/core/SeedTree.h"
#include "mgfx/procedural2B/core/SpatialKeepoutField.h"
#include "mgfx/procedural2B/environment/EcologicalFieldSet.h"
#include "mgfx/procedural2B/worlds/FormLanguage.h"
#include "mgfx/procedural2B/surfaces/SculpturalLightBaker.h"

namespace mgfx::procedural2B::surfaces { class SurfaceBakeCache; }

namespace mgfx::procedural2B::worlds {

// Append new presets so existing recipe identities keep their numeric values.
// StillCircle..MineralMemory are single-panel pattern studies (not worlds);
// ContemplativeSanctuary is the Room04b1 contemplative sanctuary world preset.
enum class WorldPreset : std::uint8_t {
    Zen, BioCyber, Hangar, Forest, StillCircle,
    ResonantSand, LotusResonance, QuietLattice, Harmonograph,
    RiverOfOneField, MineralMemory, ContemplativeSanctuary,
    MineralRiverSanctuary, FlowRealizations, GyroidRosetteRelief,
    ArchiveOrbitalNight, ArchiveCyanGrid, ArchiveAmberCircuit,
    ArchiveMistGrove, ArchiveDeepGrove, ArchiveLeafGrove, FlowSanctuary, FlowBridge
};
[[nodiscard]] constexpr bool isArchiveStyle(WorldPreset preset) noexcept {
    return preset >= WorldPreset::ArchiveOrbitalNight && preset <= WorldPreset::ArchiveLeafGrove;
}
// An opt-in representation choice for the FlowRealizations study only.
// Append opt-in realizations: the first four values retain their sealed identities.
enum class PatternRealization : std::uint8_t { Triptych, Texture, Relief, Tube, TubePolyline };
[[nodiscard]] constexpr bool isPatternStudy(WorldPreset preset) noexcept {
    return preset == WorldPreset::StillCircle || preset == WorldPreset::ResonantSand ||
           preset == WorldPreset::LotusResonance || preset == WorldPreset::QuietLattice ||
           preset == WorldPreset::Harmonograph || preset == WorldPreset::RiverOfOneField ||
           preset == WorldPreset::MineralMemory || preset == WorldPreset::FlowRealizations ||
           preset == WorldPreset::GyroidRosetteRelief;
}
struct WorldIntent {
    std::uint64_t seed = 42;
    WorldPreset preset = WorldPreset::Zen;
    float density = 1.0f;
    float botany = 1.0f;
    float circuitry = 0.25f;
    float floorY = 0.0f;
    float centerZ = -2.0f;
    bool starfield = true;
    bool openPortal = false;
    float warmth = 0.5f;
    float organicCurvature = 0.5f;
    float symmetry = 0.5f;
    float patina = 0.5f;
    float emissiveActivity = 0.5f;
    std::uint32_t morphologyComplexity = 1u;
    PatternRealization realization{PatternRealization::Triptych};
};

struct BotanicalCandidate {
    std::uint32_t id = 0;
    math::vec3 position{0.0f};
    float yaw = 0.0f;
    float activationRank = 0.0f;
    std::uint32_t species = 0;
};

// Explicit world-space surface frame. U cross V points inward; halfExtent is
// expressed in meters. Stable IDs and positions do not depend on density.
struct AttachmentFrame {
    math::vec3 origin{0.0f};
    math::vec3 axisU{0.0f};
    math::vec3 axisV{0.0f};
    math::vec3 normal{0.0f};
    math::vec2 halfExtent{0.0f};
};
struct PreparedWallBay {
    std::uint32_t id = 0;
    int side = 0;
    std::uint32_t motif = 0;
    // Seed-scoped identity of the shared normalized motif graph attached at
    // this bay's physical frame. It can be shared by many bays.
    std::uint64_t patternGraphId = 0;
    float centerZ = 0;
    float nearZ = 0;
    float length = 0;
    float activationRank = 0;
    bool enabled = false;
    bool active = false;
    AttachmentFrame attachment;
};
struct BasinFootprint {
    std::uint32_t id = 0;
    math::vec2 minXZ{0.0f};
    math::vec2 maxXZ{0.0f};
    float elevation = 0;
};
struct GroundFootprint {
    std::uint32_t id = 0;
    math::vec2 minXZ{0.0f};
    math::vec2 maxXZ{0.0f};
    std::uint32_t cellsX = 0;
    std::uint32_t cellsZ = 0;
};
struct PreparedStone {
    std::uint32_t id = 0;
    math::vec3 position{0.0f};
    math::vec3 scale{1.0f};
    float yaw = 0;
    float activationRank = 0;
    bool selected = false;
};
// Forest elevation is resolved once at composition admission, after its
// keepout-dependent terrain field exists and before domain generation begins.
struct PreparedForestTree {
    std::uint32_t id = 0;
    math::vec2 xz{0.0f};
    float yaw = 0;
    float activationRank = 0;
    bool selected = false;
    std::optional<float> elevation;
};
struct PreparedForestStone {
    std::uint32_t id = 0;
    math::vec2 xz{0.0f};
    math::vec3 scale{1.0f};
    float yaw = 0;
    float activationRank = 0;
    bool selected = false;
    std::optional<float> elevation;
};
enum class ForestUndergrowthRole : std::uint8_t { Fern, Flower };
struct PreparedForestUndergrowth {
    std::uint32_t id = 0;
    std::uint32_t parentTreeId = 0;
    math::vec2 xz{0.0f};
    float yaw = 0;
    float activationRank = 0;
    std::optional<float> elevation;
    ForestUndergrowthRole role = ForestUndergrowthRole::Fern;
};
enum class GardenChildRole : std::uint8_t { Fern, Lotus };
struct PreparedGardenChild {
    std::uint32_t id = 0;
    std::uint32_t parentCandidateId = 0;
    GardenChildRole role = GardenChildRole::Fern;
    math::vec2 xz{0.0f};
    float yaw = 0;
    float activationRank = 0;
    bool parentSelected = false;
    bool selected = false;
    // Remains unknown until the generated sand field/mesh is realized.
    std::optional<float> elevation;
};
enum class StoneRegion : std::uint8_t { Garden, Forest };
enum class MossAttachmentKind : std::uint8_t { PrototypeTop };
struct PreparedMossAnchor {
    std::uint32_t parentStoneId = 0;
    StoneRegion region = StoneRegion::Garden;
    MossAttachmentKind kind = MossAttachmentKind::PrototypeTop;
    float activationRank = 0;
    bool selected = false;
};
// The radial values describe the clearing field inputs, including its warp;
// they do not assert that the resulting boundary is an exact circular disc.
struct ForestClearingMask {
    math::vec2 centerXZ{0.0f};
    float innerRadius = 0;
    float outerRadius = 0;
};

// All layout dependencies exist before a producer starts. Candidate universe
// and placement are independent of representation tier and active density.
struct PreparedWorldLayout {
    float floorY = 0.0f;
    float centerZ = -2.0f;
    float hallHalfWidth = 7.5f;
    float hallHalfDepth = 10.5f;
    float ceilingHeight = 5.4f;
    math::vec2 courtHalfExtent{2.5f, 5.0f};
    std::vector<BotanicalCandidate> candidates;
    std::vector<PreparedWallBay> wallBays;
    BasinFootprint walkableCourt;
    std::vector<BasinFootprint> basins;
    std::vector<GroundFootprint> forestGrounds;
    std::vector<PreparedStone> gardenStones;
    std::vector<PreparedForestTree> forestTrees;
    std::vector<PreparedForestStone> forestStones;
    // Suitability/selection is evaluated after the actual forest fields exist.
    std::vector<PreparedForestUndergrowth> forestUndergrowth;
    std::vector<PreparedGardenChild> gardenChildren;
    std::vector<PreparedMossAnchor> mossAnchors;
    std::optional<ForestClearingMask> forestClearing;
    std::optional<GroundFootprint> forestPath;
    environment::EcologicalFieldConfig forestFieldConfig;
    // Empty before keepout-dependent attachment resolution or for non-forest worlds.
    std::string forestFieldSha256;
    surfaces::SculpturalLightRig lightRig;
    FormLanguageVector form;
    std::string semanticSha256;
};

enum class DomainKind : std::uint8_t { Court, Architecture, Garden, Sky, FlowInserts };
struct DomainDescriptor {
    std::string id;
    DomainKind kind = DomainKind::Court;
    std::uint32_t allowancePercent = 0;
    bool required = false;
};
struct WorldPlan {
    WorldIntent intent;
    GenerationPolicy policy;
    PreparedWorldLayout layout;
    std::vector<DomainDescriptor> domains;
};
struct CompiledDomain {
    std::string id;
    DomainKind kind = DomainKind::Court;
    CompiledWorld world;
    bool placementCertified = false;
    std::optional<double> clearanceLowerBound;
    std::size_t placementWorkItems = 0;
};
struct CompiledComposition {
    WorldPlan plan;
    std::vector<CompiledDomain> domains;
    GenerationCost cost;
    std::string contentSha256;
    std::string modulesSha256;
};

[[nodiscard]] WorldPlan prepareWorldPlan(const WorldIntent& intent,
                                         const GenerationPolicy& policy);
[[nodiscard]] CompiledComposition compileComposition(WorldPlan plan,
    const ISpatialKeepoutField& keepout, core::TaskGraph* leafWorkers = nullptr,
    surfaces::SurfaceBakeCache* surfaceCache = nullptr);

// Shared producers, consumed by app and standalone showcase. No app identity.
[[nodiscard]] CompiledWorld synthesizeCompositionDomain(const WorldPlan& plan,
    const DomainDescriptor& domain, const ISpatialKeepoutField& keepout,
    core::TaskGraph* leafWorkers, surfaces::SurfaceBakeCache* surfaceCache);

} // namespace mgfx::procedural2B::worlds
