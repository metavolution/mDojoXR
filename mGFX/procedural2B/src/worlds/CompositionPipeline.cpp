#include "mgfx/procedural2B/worlds/CompositionPipeline.h"

#include <algorithm>
#include <bit>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include "mgfx/math/Bounds.h"
#include "mgfx/procedural2B/Proc2BConfig.h"
#include "mgfx/procedural2B/core/PlacementValidation.h"
#include "mgfx/procedural2B/worlds/ArchiveStylesDomains.h"
#include "mgfx/procedural2B/worlds/ArchiveStarfieldWall.h"
#include "mgfx/scene/DynamicInstance.h"

namespace mgfx::procedural2B::worlds {
#if MGFX_HAS_PROC2B_PATTERNS && MGFX_HAS_PROC2B_SURFACES && MGFX_HAS_PROC2B_GEOMETRY
[[nodiscard]] CompiledWorld synthesizePatternStudy(const WorldPlan& plan,
    core::TaskGraph* leafWorkers, surfaces::SurfaceBakeCache* surfaceCache);
#endif
namespace {
// Fixed field widths: semantic identity does not depend on native padding,
// endianness, tier, worker scheduling or the number of admitted candidates.
struct LayoutHash {
    Sha256Hasher hash;
    void integer(std::uint64_t n) {
        for (int i = 0; i < 8; ++i) { const auto b = static_cast<std::uint8_t>(n >> (8*i)); hash.update(&b, 1); }
    }
    void scalar(float f) { integer(std::bit_cast<std::uint32_t>(f)); }
    void text(std::string_view s) { integer(s.size()); hash.updateString(s); }
    void vec2(const math::vec2& v) { scalar(v.x); scalar(v.y); }
    void vec3(const math::vec3& v) { scalar(v.x); scalar(v.y); scalar(v.z); }
};
void require(bool condition, const char* reason) {
    if (!condition) throw GenerationAdmissionError(AdmissionFailure::InvalidInput, reason);
}

const char* placementReasonName(PlacementReason reason) noexcept {
    switch (reason) {
    case PlacementReason::None: return "none";
    case PlacementReason::InvalidPolicy: return "invalid policy";
    case PlacementReason::InvalidGeometry: return "invalid geometry";
    case PlacementReason::UnsupportedAnimation: return "unsupported animation";
    case PlacementReason::InvalidField: return "invalid keepout field";
    case PlacementReason::ExemptionOutsideDomain: return "floor exemption outside domain";
    case PlacementReason::ClearanceViolation: return "clearance violation";
    case PlacementReason::WorkLimit: return "placement work limit";
    case PlacementReason::SubdivisionLimit: return "placement subdivision limit";
    case PlacementReason::NoGeometry: return "no geometry";
    case PlacementReason::UnknownSolidTopology: return "unknown solid topology";
    case PlacementReason::PossibleSolidContainment: return "possible solid containment";
    }
    return "unrecognized placement reason";
}

bool rigidYawTranslation(const math::mat4& m) {
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r)
            if (!std::isfinite(m[c][r])) return false;
    constexpr double tolerance = 1.0e-4;
    const auto near = [=](double a, double b) { return std::abs(a - b) <= tolerance; };
    const double x0 = m[0][0], x2 = m[0][2], z0 = m[2][0], z2 = m[2][2];
    return m[0][3] == 0.0f && m[1][3] == 0.0f && m[2][3] == 0.0f && m[3][3] == 1.0f &&
        near(m[0][1], 0.0) && near(m[2][1], 0.0) && near(m[1][0], 0.0) &&
        near(m[1][2], 0.0) && near(m[1][1], 1.0) &&
        near(x0*x0 + x2*x2, 1.0) && near(z0*z0 + z2*z2, 1.0) &&
        near(x0*z0 + x2*z2, 0.0) && near(x0*z2 - z0*x2, 1.0);
}

bool identityTransform(const math::mat4& m) {
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r)
            if (m[c][r] != (c == r ? 1.0f : 0.0f)) return false;
    return true;
}

// An open landscape must be an actual rectangular heightfield, rather than a
// name-based exemption that could hide the boundary of an enclosing solid.
bool matchesHeightfield(const scene::MeshData& mesh, const std::vector<GroundFootprint>& grids,
                        bool sandDiagonal) {
    std::size_t vertexBase = 0, indexBase = 0;
    for (const auto& grid : grids) {
        if (!grid.cellsX || !grid.cellsZ || grid.cellsX > 256 || grid.cellsZ > 256 ||
            !(grid.maxXZ.x > grid.minXZ.x) || !(grid.maxXZ.y > grid.minXZ.y)) return false;
        const std::size_t stride = static_cast<std::size_t>(grid.cellsX) + 1u;
        const std::size_t vertices = stride * (static_cast<std::size_t>(grid.cellsZ) + 1u);
        const std::size_t indices = static_cast<std::size_t>(grid.cellsX) * grid.cellsZ * 6u;
        if (vertexBase > mesh.vertices.size() || vertices > mesh.vertices.size() - vertexBase ||
            indexBase > mesh.indices.size() || indices > mesh.indices.size() - indexBase) return false;
        for (std::uint32_t z = 0; z <= grid.cellsZ; ++z) {
            const float expectedZ = glm::mix(grid.minXZ.y, grid.maxXZ.y, static_cast<float>(z) / grid.cellsZ);
            for (std::uint32_t x = 0; x <= grid.cellsX; ++x) {
                const float expectedX = glm::mix(grid.minXZ.x, grid.maxXZ.x, static_cast<float>(x) / grid.cellsX);
                const auto& p = mesh.vertices[vertexBase + z * stride + x].position;
                if (p.x != expectedX || p.z != expectedZ || !std::isfinite(p.y)) return false;
            }
        }
        std::size_t at = indexBase;
        for (std::uint32_t z = 0; z < grid.cellsZ; ++z) {
            for (std::uint32_t x = 0; x < grid.cellsX; ++x) {
                const auto a = static_cast<std::uint32_t>(vertexBase + z * stride + x);
                const auto b = static_cast<std::uint32_t>(a + 1u);
                const auto c = static_cast<std::uint32_t>(a + stride);
                const auto d = static_cast<std::uint32_t>(c + 1u);
                const std::array<std::uint32_t, 6> expected = sandDiagonal
                    ? std::array<std::uint32_t, 6>{a, c, d, a, d, b}
                    : std::array<std::uint32_t, 6>{a, c, b, b, c, d};
                for (const auto index : expected) if (mesh.indices[at++] != index) return false;
            }
        }
        vertexBase += vertices;
        indexBase += indices;
    }
    return !grids.empty() && vertexBase == mesh.vertices.size() && indexBase == mesh.indices.size();
}

void hashPreparedPlacements(LayoutHash& h, const PreparedWorldLayout& l) {
    h.integer(l.walkableCourt.id); h.vec2(l.walkableCourt.minXZ); h.vec2(l.walkableCourt.maxXZ);
    h.scalar(l.walkableCourt.elevation);
    h.integer(l.wallBays.size());
    for (const auto& bay : l.wallBays) {
        h.integer(bay.id); h.integer(static_cast<std::uint64_t>(static_cast<std::int64_t>(bay.side)));
        h.integer(bay.motif); h.integer(bay.patternGraphId); h.scalar(bay.centerZ); h.scalar(bay.nearZ); h.scalar(bay.length);
        h.scalar(bay.activationRank); h.integer(bay.enabled); h.integer(bay.active);
        h.vec3(bay.attachment.origin); h.vec3(bay.attachment.axisU); h.vec3(bay.attachment.axisV);
        h.vec3(bay.attachment.normal); h.vec2(bay.attachment.halfExtent);
    }
    h.integer(l.basins.size());
    for (const auto& basin : l.basins) {
        h.integer(basin.id); h.vec2(basin.minXZ); h.vec2(basin.maxXZ); h.scalar(basin.elevation);
    }
    h.integer(l.forestGrounds.size());
    for (const auto& ground : l.forestGrounds) {
        h.integer(ground.id); h.vec2(ground.minXZ); h.vec2(ground.maxXZ);
        h.integer(ground.cellsX); h.integer(ground.cellsZ);
    }
    h.integer(l.gardenStones.size());
    for (const auto& stone : l.gardenStones) {
        h.integer(stone.id); h.vec3(stone.position); h.vec3(stone.scale); h.scalar(stone.yaw);
        h.scalar(stone.activationRank); h.integer(stone.selected);
    }
    h.integer(l.forestTrees.size());
    for (const auto& tree : l.forestTrees) {
        h.integer(tree.id); h.vec2(tree.xz); h.scalar(tree.yaw); h.scalar(tree.activationRank); h.integer(tree.selected);
        h.integer(tree.elevation.has_value()); if (tree.elevation) h.scalar(*tree.elevation);
    }
    h.integer(l.forestStones.size());
    for (const auto& stone : l.forestStones) {
        h.integer(stone.id); h.vec2(stone.xz); h.vec3(stone.scale); h.scalar(stone.yaw);
        h.scalar(stone.activationRank); h.integer(stone.selected);
        h.integer(stone.elevation.has_value()); if (stone.elevation) h.scalar(*stone.elevation);
    }
    h.integer(l.forestUndergrowth.size());
    for (const auto& plant : l.forestUndergrowth) {
        h.integer(plant.id); h.integer(plant.parentTreeId); h.vec2(plant.xz);
        h.scalar(plant.yaw); h.scalar(plant.activationRank);
        h.integer(plant.elevation.has_value()); if (plant.elevation) h.scalar(*plant.elevation);
        h.integer(static_cast<std::uint8_t>(plant.role));
    }
    h.integer(l.gardenChildren.size());
    for (const auto& child : l.gardenChildren) {
        h.integer(child.id); h.integer(child.parentCandidateId); h.integer(static_cast<std::uint8_t>(child.role));
        h.vec2(child.xz); h.scalar(child.yaw); h.scalar(child.activationRank);
        h.integer(child.parentSelected); h.integer(child.selected);
        h.integer(child.elevation.has_value()); if (child.elevation) h.scalar(*child.elevation);
    }
    h.integer(l.mossAnchors.size());
    for (const auto& anchor : l.mossAnchors) {
        h.integer(anchor.parentStoneId); h.integer(static_cast<std::uint8_t>(anchor.region));
        h.integer(static_cast<std::uint8_t>(anchor.kind)); h.scalar(anchor.activationRank); h.integer(anchor.selected);
    }
    h.integer(l.forestClearing.has_value());
    if (l.forestClearing) {
        h.vec2(l.forestClearing->centerXZ); h.scalar(l.forestClearing->innerRadius); h.scalar(l.forestClearing->outerRadius);
    }
    h.integer(l.forestPath.has_value());
    if (l.forestPath) {
        h.integer(l.forestPath->id); h.vec2(l.forestPath->minXZ); h.vec2(l.forestPath->maxXZ);
        h.integer(l.forestPath->cellsX); h.integer(l.forestPath->cellsZ);
    }
    const auto& field = l.forestFieldConfig;
    h.vec2(field.clearingCenterXZ); h.scalar(field.clearingInnerRadius); h.scalar(field.clearingOuterRadius);
    h.scalar(field.baseFloorY); h.scalar(field.valleyRiseHeight); h.text(l.forestFieldSha256);
}

// Producer/realization tags for single-panel pattern studies. Surface v2 is the
// shared grid raster; changing either side intentionally changes the identity.
std::string_view patternStudyTag(WorldPreset preset) {
    switch (preset) {
    case WorldPreset::StillCircle: return "pattern-study/enso-stroke-v1/surface-v2/panel-2m-v1";
    case WorldPreset::ResonantSand: return "pattern-study/wave-interference-v1/surface-v2/panel-2m-v1";
    case WorldPreset::LotusResonance:
        return "pattern-study/polar-rosette-v1+wave-interference-v1/surface-v2/panel-2m-v1";
    case WorldPreset::QuietLattice: return "pattern-study/harmonic-lissajous-v1/surface-v2/panel-2m-v1";
    case WorldPreset::Harmonograph: return "pattern-study/harmonic-harmonograph-v1/surface-v2/panel-2m-v1";
    case WorldPreset::RiverOfOneField:
        return "pattern-study/flow-lines-v1+wave-interference-v1/surface-v2/panel-2m-v1";
    case WorldPreset::MineralMemory:
        return "pattern-study/strata-contours-v1/surface-v2/panel-2m-v1";
    case WorldPreset::FlowRealizations:
        return "pattern-study/flow-realizations-v1/flow-lines-v1";
    case WorldPreset::GyroidRosetteRelief:
        return "pattern-study/gyroid-rosette-relief-v1/surface-v2/path-graph-bridge-v1";
    case WorldPreset::Zen: case WorldPreset::BioCyber: case WorldPreset::Hangar: case WorldPreset::Forest:
    case WorldPreset::ContemplativeSanctuary: case WorldPreset::MineralRiverSanctuary:
    case WorldPreset::ArchiveOrbitalNight: case WorldPreset::ArchiveCyanGrid:
    case WorldPreset::ArchiveAmberCircuit: case WorldPreset::ArchiveMistGrove:
    case WorldPreset::ArchiveDeepGrove: case WorldPreset::ArchiveLeafGrove: case WorldPreset::FlowSanctuary:
    case WorldPreset::FlowBridge:
        break;
    }
    return {};
}

std::string semanticFingerprint(const WorldIntent& intent, const PreparedWorldLayout& layout) {
    LayoutHash h;
    h.text("mgfx.proc2b.semantic-layout.v3");
    if (intent.preset == WorldPreset::ArchiveCyanGrid) {
        h.text("archive-styles-v1/crown-strategies-v1/timber-pbr-v1");
        h.text(kArchiveStarfieldWallVersion);
    } else if (intent.preset == WorldPreset::FlowSanctuary) {
        h.text("flow-sanctuary-v3/metric-wall-relief-v1/flow-realizations-metric-v1/metric-materials-v2");
    } else if (intent.preset == WorldPreset::FlowBridge) {
        h.text("flow-bridge-v1/metric-wall-relief-v1/flow-realizations-metric-v1/metric-materials-v2");
    } else if (isArchiveStyle(intent.preset))
        h.text("archive-styles-v1/crown-strategies-v1");
    else if (intent.preset == WorldPreset::MineralRiverSanctuary)
        h.text("strata-contours-v1/flow-lines-v1/path-graph-bridge-v1/mineral-river-sanctuary-v1");
    else if (intent.preset == WorldPreset::ContemplativeSanctuary)
        h.text("enso-stroke-v1/polar-rosette-v1/wave-interference-v1/flow-lines-v1/path-graph-bridge-v1");
    else
        h.text("cellular-graph-v1/circuit-graph-v1/mycelium-graph-v1/space-colonization-graph-v1");
    if (isPatternStudy(intent.preset))
        h.text(patternStudyTag(intent.preset));
    // The layout and realization differ between triptych and centered singles.
    // The source motif has its own mode-independent identity in the producer.
    // Restrict this extension to the new study to preserve old hash preimages.
    if (intent.preset == WorldPreset::FlowRealizations) {
        h.text("flow-realizations-layout-v1");
        h.integer(static_cast<std::uint8_t>(intent.realization));
        if (intent.realization == PatternRealization::TubePolyline)
            h.text("tube-polyline-v1");
    }
    h.integer(intent.seed);
    h.integer(static_cast<std::uint8_t>(intent.preset));
    // Density and family multipliers also affect field-qualified children,
    // whose final suitability is evaluated after this layout is prepared.
    h.scalar(intent.density); h.scalar(intent.botany); h.scalar(intent.circuitry);
    h.scalar(layout.floorY); h.scalar(layout.centerZ); h.scalar(layout.hallHalfWidth);
    h.scalar(layout.hallHalfDepth); h.scalar(layout.ceilingHeight);
    h.scalar(layout.courtHalfExtent.x); h.scalar(layout.courtHalfExtent.y);
    h.integer(intent.openPortal); h.integer(intent.starfield);
    h.scalar(intent.warmth); h.scalar(intent.organicCurvature); h.scalar(intent.symmetry);
    h.scalar(intent.patina); h.scalar(intent.emissiveActivity); h.integer(intent.morphologyComplexity);
    h.integer(layout.candidates.size());
    for (const auto& c : layout.candidates) {
        h.integer(c.id); h.scalar(c.position.x); h.scalar(c.position.y); h.scalar(c.position.z);
        h.scalar(c.yaw); h.scalar(c.activationRank); h.integer(c.species);
    }
    hashPreparedPlacements(h, layout);
    return h.hash.finalizeHex();
}

// WorldPlan is public mutable data. Check every producer input against a fresh
// preparation before trusting its semantic digest or allocating domain work.
std::string preparedPlanFingerprint(const WorldPlan& plan) {
    const auto& l = plan.layout;
    const auto& f = l.form;
    const auto& rig = l.lightRig;
    require(l.candidates.size() <= 12 && l.wallBays.size() <= 16 && l.basins.size() <= 2 && l.forestGrounds.size() <= 2 &&
        l.gardenStones.size() <= 8 && l.forestTrees.size() <= 12 && l.forestStones.size() <= 12 &&
        l.forestUndergrowth.size() <= 24 && l.gardenChildren.size() <= 24 && l.mossAnchors.size() <= 20 &&
        rig.bounceEmitters.size() <= 12 &&
        !rig.customAmbientOcclusion && plan.domains.size() <= 8 && l.semanticSha256.size() == 64 &&
        (l.forestFieldSha256.empty() || l.forestFieldSha256.size() == 64),
        "unrecognized prepared layout or lighting callback");
    LayoutHash h;
    h.text("mgfx.proc2b.prepared-plan.v1");
    h.scalar(l.floorY); h.scalar(l.centerZ); h.scalar(l.hallHalfWidth); h.scalar(l.hallHalfDepth);
    h.scalar(l.ceilingHeight); h.scalar(l.courtHalfExtent.x); h.scalar(l.courtHalfExtent.y);
    h.scalar(f.botanicalOrganic); h.scalar(f.zenMinimalism); h.scalar(f.cyberCircuitry);
    h.scalar(f.sacredLuminance); h.scalar(f.monolithicGravity); h.scalar(f.weatheredPatina);
    h.vec3(f.timberPrimary); h.vec3(f.timberDark); h.vec3(f.stonePrimary); h.vec3(f.sandTint);
    h.vec3(f.emissivePrimary); h.vec3(f.emissiveSecondary);
    h.vec3(rig.skyIrradiance); h.vec3(rig.groundIrradiance); h.vec3(rig.keyDirection); h.vec3(rig.keyColor);
    h.scalar(rig.keyStrengthOnUnlit); h.scalar(rig.keyStrengthOnPbr); h.scalar(rig.floorY);
    h.scalar(rig.floorContactAoRange); h.scalar(rig.floorContactAoStrength);
    h.integer(rig.bounceEmitters.size());
    for (const auto& e : rig.bounceEmitters) {
        h.vec3(e.position); h.vec3(e.linearColor); h.scalar(e.radius); h.scalar(e.intensity);
    }
    h.integer(l.candidates.size());
    for (const auto& c : l.candidates) {
        h.integer(c.id); h.vec3(c.position); h.scalar(c.yaw); h.scalar(c.activationRank); h.integer(c.species);
    }
    hashPreparedPlacements(h, l);
    h.text(l.semanticSha256); h.integer(plan.domains.size());
    for (const auto& d : plan.domains) {
        require(!d.id.empty() && d.id.size() <= 128, "invalid domain identifier");
        h.text(d.id); h.integer(static_cast<std::uint8_t>(d.kind));
        h.integer(d.allowancePercent); h.integer(d.required);
    }
    return h.hash.finalizeHex();
}

void resolveForestAttachments(WorldPlan& plan, const ISpatialKeepoutField& keepout,
                              const BoxDeckKeepoutField* box) {
    auto& layout = plan.layout;
    LayoutHash fieldHash;
    fieldHash.text("mgfx.proc2b.forest-field.v1");
    fieldHash.integer(plan.intent.seed);
    fieldHash.vec2(layout.forestFieldConfig.clearingCenterXZ);
    fieldHash.scalar(layout.forestFieldConfig.clearingInnerRadius);
    fieldHash.scalar(layout.forestFieldConfig.clearingOuterRadius);
    fieldHash.scalar(layout.forestFieldConfig.baseFloorY);
    fieldHash.scalar(layout.forestFieldConfig.valleyRiseHeight);
    fieldHash.scalar(keepout.deckElevationY());
    if (box) {
        fieldHash.text("box-deck-sdf-v1");
        fieldHash.vec3(box->center()); fieldHash.vec3(box->halfExtents());
    } else fieldHash.text("empty-keepout-v1");
    layout.forestFieldSha256 = fieldHash.hash.finalizeHex();
    const auto seed = SeedTree(plan.intent.seed).child("forest-clearing-v1").child("ecology");
    const environment::EcologicalFieldSet field(layout.forestFieldConfig, seed, &keepout);
    const auto elevation = [&](const math::vec2& xz) {
        for (const auto& ground : layout.forestGrounds) {
            if (xz.x < ground.minXZ.x || xz.x > ground.maxXZ.x ||
                xz.y < ground.minXZ.y || xz.y > ground.maxXZ.y) continue;
            require(ground.cellsX > 0 && ground.cellsZ > 0 &&
                ground.maxXZ.x > ground.minXZ.x && ground.maxXZ.y > ground.minXZ.y,
                "invalid forest ground grid");
            const auto cell = [](float p, float lo, float hi, std::uint32_t count) {
                const double scaled = (static_cast<double>(p) - lo) /
                    (static_cast<double>(hi) - lo) * count;
                return std::min(static_cast<std::uint32_t>(std::max(0.0, std::floor(scaled))), count - 1u);
            };
            const auto ix = cell(xz.x, ground.minXZ.x, ground.maxXZ.x, ground.cellsX);
            const auto iz = cell(xz.y, ground.minXZ.y, ground.maxXZ.y, ground.cellsZ);
            // Match appendForestGround's float coordinate generation exactly,
            // then interpolate the same two triangles, not the analytic field
            // at the attachment position.
            const auto grid = [](float lo, float hi, std::uint32_t i, std::uint32_t n) {
                return glm::mix(lo, hi, static_cast<float>(i) / n);
            };
            const float x0 = grid(ground.minXZ.x, ground.maxXZ.x, ix, ground.cellsX);
            const float x1 = grid(ground.minXZ.x, ground.maxXZ.x, ix + 1u, ground.cellsX);
            const float z0 = grid(ground.minXZ.y, ground.maxXZ.y, iz, ground.cellsZ);
            const float z1 = grid(ground.minXZ.y, ground.maxXZ.y, iz + 1u, ground.cellsZ);
            require(x1 > x0 && z1 > z0, "forest ground grid is numerically degenerate");
            const double u = std::clamp((static_cast<double>(xz.x) - x0) / (x1 - x0), 0.0, 1.0);
            const double v = std::clamp((static_cast<double>(xz.y) - z0) / (z1 - z0), 0.0, 1.0);
            const double h00 = field.terrainElevation({x0, z0});
            const double h10 = field.terrainElevation({x1, z0});
            const double h01 = field.terrainElevation({x0, z1});
            const double h11 = field.terrainElevation({x1, z1});
            const double y = u + v <= 1.0 ? (1.0 - u - v) * h00 + u * h10 + v * h01 :
                (u + v - 1.0) * h11 + (1.0 - v) * h10 + (1.0 - u) * h01;
            require(std::isfinite(y) && std::abs(y) <= std::numeric_limits<float>::max(),
                    "forest attachment elevation is non-finite");
            return static_cast<float>(y);
        }
        throw GenerationAdmissionError(AdmissionFailure::Placement, "forest attachment lies outside prepared ground");
    };
    for (auto& tree : layout.forestTrees) tree.elevation = elevation(tree.xz);
    for (auto& stone : layout.forestStones) stone.elevation = elevation(stone.xz);
    for (auto& plant : layout.forestUndergrowth) plant.elevation = elevation(plant.xz);
    layout.semanticSha256 = semanticFingerprint(plan.intent, layout);
}
}

WorldPlan prepareWorldPlan(const WorldIntent& intent, const GenerationPolicy& policy) {
    switch (intent.realization) {
    case PatternRealization::Triptych:
    case PatternRealization::Texture:
    case PatternRealization::Relief:
    case PatternRealization::Tube:
    case PatternRealization::TubePolyline:
        break;
    default:
        require(false, "invalid pattern realization");
    }
    require(intent.preset != WorldPreset::FlowBridge || intent.botany == 0.0f,
            "flow bridge does not include a botanical domain");
    require(intent.preset == WorldPreset::FlowRealizations ||
            intent.realization == PatternRealization::Triptych,
            "pattern realization is only available for the flow realizations study");
    require(std::isfinite(intent.density) && intent.density >= 0 && intent.density <= 2 &&
        std::isfinite(intent.botany) && intent.botany >= 0 && intent.botany <= 1 &&
        std::isfinite(intent.circuitry) && intent.circuitry >= 0 && intent.circuitry <= 1 &&
        std::isfinite(intent.floorY) && std::abs(intent.floorY) < 1000 &&
        std::isfinite(intent.centerZ) && std::abs(intent.centerZ) < 1000 &&
        std::isfinite(intent.warmth) && intent.warmth >= 0 && intent.warmth <= 1 &&
        std::isfinite(intent.organicCurvature) && intent.organicCurvature >= 0 && intent.organicCurvature <= 1 &&
        std::isfinite(intent.symmetry) && intent.symmetry >= 0 && intent.symmetry <= 1 &&
        std::isfinite(intent.patina) && intent.patina >= 0 && intent.patina <= 1 &&
        std::isfinite(intent.emissiveActivity) && intent.emissiveActivity >= 0 && intent.emissiveActivity <= 1 &&
        intent.morphologyComplexity <= 2, "invalid world intent");
    require(policy.compiler.strict && policy.budget.clampedDensity == intent.density,
            "world intent and resolved policy disagree");
    const auto ceiling = resolveGenerationPolicy(policy.budget.tier, intent.density, true);
    require(policy.compiler.maxUniqueTriangles <= ceiling.compiler.maxUniqueTriangles &&
        policy.compiler.maxVertices <= ceiling.compiler.maxVertices &&
        policy.compiler.maxGeometryBytes <= ceiling.compiler.maxGeometryBytes &&
        policy.compiler.maxInstances <= ceiling.compiler.maxInstances &&
        policy.compiler.maxObjects <= ceiling.compiler.maxObjects &&
        policy.compiler.maxMaterials <= ceiling.compiler.maxMaterials &&
        policy.budget.maxTriangles <= ceiling.budget.maxTriangles &&
        policy.budget.maxDrawBatches <= ceiling.budget.maxDrawBatches &&
        policy.budget.maxTextureBytes <= ceiling.budget.maxTextureBytes &&
        policy.budget.trianglesPerMeshChunk > 0 &&
        policy.budget.trianglesPerMeshChunk <= ceiling.budget.trianglesPerMeshChunk &&
        policy.budget.splineRadialSegmentsPrimary <= ceiling.budget.splineRadialSegmentsPrimary &&
        policy.budget.splineRadialSegmentsTwig <= ceiling.budget.splineRadialSegmentsTwig &&
        policy.budget.baseTileResolution <= ceiling.budget.baseTileResolution &&
        policy.budget.heroTileResolution <= ceiling.budget.heroTileResolution &&
        policy.budget.reactionDiffusionGridSize <= ceiling.budget.reactionDiffusionGridSize &&
        policy.budget.reactionDiffusionSteps <= ceiling.budget.reactionDiffusionSteps &&
        policy.budget.maxSpaceColonizationAttractors <= ceiling.budget.maxSpaceColonizationAttractors &&
        policy.budget.maxExtendedPbrMaterials <= ceiling.budget.maxExtendedPbrMaterials &&
        policy.budget.maxPunctualLights <= ceiling.budget.maxPunctualLights &&
        (!policy.budget.emitClusteredPunctualLights || ceiling.budget.emitClusteredPunctualLights) &&
        (!policy.budget.selectiveUnlitArchitecture || ceiling.budget.selectiveUnlitArchitecture) &&
        policy.maxReplayItems <= ceiling.maxReplayItems && policy.maxLivingGroups <= ceiling.maxLivingGroups &&
        !policy.compiler.generatorVersion.empty() && policy.compiler.generatorVersion.size() <= 256 &&
        !policy.compiler.buildFingerprint.empty() && policy.compiler.buildFingerprint.size() <= 256 &&
        !policy.compiler.numericPolicy.empty() && policy.compiler.numericPolicy.size() <= 256,
        "generation policy exceeds profile or has invalid identity");
    // Positive density always activates both signature motifs in this preset.
    // Their filtered strokes require at least 128 pixels per tile; do not
    // silently exceed a caller's smaller base resolution to produce them.
    if (intent.preset == WorldPreset::MineralRiverSanctuary && intent.density > 0.0f &&
        policy.budget.baseTileResolution < 128u)
        throw GenerationAdmissionError(AdmissionFailure::TextureBudget,
            "mineral river sanctuary panels require a base tile resolution of at least 128");
    bool available = false;
    switch (intent.preset) {
    case WorldPreset::Zen: available = MGFX_HAS_PROC2B_WORLD_ZEN_DOJO; break;
    case WorldPreset::BioCyber: available = MGFX_HAS_PROC2B_WORLD_BIOCYBER; break;
    case WorldPreset::Hangar: available = MGFX_HAS_PROC2B_WORLD_HANGAR; break;
    case WorldPreset::Forest: available = MGFX_HAS_PROC2B_WORLD_FOREST; break;
    case WorldPreset::StillCircle:
    case WorldPreset::ResonantSand:
    case WorldPreset::LotusResonance:
    case WorldPreset::QuietLattice:
    case WorldPreset::Harmonograph:
    case WorldPreset::RiverOfOneField:
    case WorldPreset::MineralMemory:
    case WorldPreset::FlowRealizations:
    case WorldPreset::GyroidRosetteRelief:
        available = MGFX_HAS_PROC2B_PATTERNS && MGFX_HAS_PROC2B_SURFACES && MGFX_HAS_PROC2B_GEOMETRY;
        break;
    case WorldPreset::ContemplativeSanctuary:
    case WorldPreset::MineralRiverSanctuary:
    case WorldPreset::FlowSanctuary:
    case WorldPreset::FlowBridge:
        available = MGFX_HAS_PROC2B_WORLD_ZEN_DOJO && MGFX_HAS_PROC2B_PATTERNS &&
                    MGFX_HAS_PROC2B_SURFACES && MGFX_HAS_PROC2B_GEOMETRY;
        break;
    case WorldPreset::ArchiveOrbitalNight: case WorldPreset::ArchiveCyanGrid:
    case WorldPreset::ArchiveAmberCircuit: case WorldPreset::ArchiveMistGrove:
    case WorldPreset::ArchiveDeepGrove: case WorldPreset::ArchiveLeafGrove:
        available = MGFX_HAS_PROC2B_WORLDS && MGFX_HAS_PROC2B_ENVIRONMENT && MGFX_HAS_PROC2B_GEOMETRY;
        break;
    }
    require(available, "requested world is not compiled in");
    require(isArchiveStyle(intent.preset) || isPatternStudy(intent.preset) || MGFX_HAS_PROC2B_BOTANY || intent.botany == 0 || intent.density == 0,
            "requested botanical content is not compiled in; explicitly choose botany=0");
    WorldPlan plan;
    plan.intent = intent;
    plan.policy = policy;
    auto& layout = plan.layout;
    layout.floorY = intent.floorY;
    layout.centerZ = intent.centerZ;
    if (isPatternStudy(intent.preset)) {
        // The study is one bounded, independently admitted scene. Its layout
        // is prepared here, never spliced into an already compiled world.
        layout.lightRig.floorY = intent.floorY;
        layout.semanticSha256 = semanticFingerprint(intent, layout);
        plan.domains = {{"pattern-study", DomainKind::Architecture, 100, true}};
        return plan;
    }
    if (isArchiveStyle(intent.preset)) {
        layout.walkableCourt = {0u, {-4.5f, intent.centerZ - 10.0f},
            {4.5f, intent.centerZ + 10.0f}, intent.floorY};
        layout.lightRig.floorY = intent.floorY;
        layout.semanticSha256 = semanticFingerprint(intent, layout);
        plan.domains = {{"court", DomainKind::Court, 25, true},
                        {"architecture", DomainKind::Architecture, 50, true},
                        {"garden", DomainKind::Garden, 25, false}};
        if (intent.preset == WorldPreset::ArchiveCyanGrid) {
            // Keep the signature floor's allocation. Stars get explicit,
            // separately admitted slices from the optional garden share.
            plan.domains.back().allowancePercent = 13;
            plan.domains.push_back({"archive-wall-stars-far", DomainKind::Sky, 4, true});
            plan.domains.push_back({"archive-wall-stars-mid", DomainKind::Sky, 4, true});
            plan.domains.push_back({"archive-wall-stars-near", DomainKind::Sky, 4, true});
        }
        return plan;
    }
    switch (intent.preset) {
    case WorldPreset::Zen: layout.form = presets::zenBotanicalDojo(); break;
    case WorldPreset::BioCyber: layout.form = presets::jediShaolinSanctum(); break;
    case WorldPreset::Hangar:
        layout.form = presets::retroSpaceshipHangar(); layout.ceilingHeight = 7.5f; break;
    case WorldPreset::Forest: layout.form = presets::forestLichtung(); break;
    case WorldPreset::ContemplativeSanctuary:
        layout.form = presets::contemplativeSanctuary(); break;
    case WorldPreset::MineralRiverSanctuary:
        layout.form = presets::mineralRiverSanctuary(); break;
    case WorldPreset::FlowSanctuary:
        layout.form = presets::contemplativeSanctuary();
        layout.form.timberPrimary = {0.40f, 0.34f, 0.27f};
        layout.form.timberDark = {0.14f, 0.18f, 0.20f};
        layout.form.sandTint = {0.58f, 0.58f, 0.51f};
        break;
    case WorldPreset::FlowBridge:
        // A wider, shorter bridge hall with a framed forward bulkhead.
        layout.form = presets::contemplativeSanctuary();
        layout.form.timberPrimary = {0.26f, 0.31f, 0.32f};
        layout.form.timberDark = {0.08f, 0.13f, 0.16f};
        layout.form.sandTint = {0.49f, 0.56f, 0.57f};
        layout.hallHalfWidth = 8.0f;
        layout.hallHalfDepth = 9.0f;
        layout.ceilingHeight = 5.0f;
        break;
    case WorldPreset::StillCircle:
    case WorldPreset::ResonantSand:
    case WorldPreset::LotusResonance:
    case WorldPreset::QuietLattice:
    case WorldPreset::Harmonograph:
    case WorldPreset::RiverOfOneField:
    case WorldPreset::MineralMemory:
    case WorldPreset::FlowRealizations:
    case WorldPreset::GyroidRosetteRelief: break; // returned above
    case WorldPreset::ArchiveOrbitalNight: case WorldPreset::ArchiveCyanGrid:
    case WorldPreset::ArchiveAmberCircuit: case WorldPreset::ArchiveMistGrove:
    case WorldPreset::ArchiveDeepGrove: case WorldPreset::ArchiveLeafGrove: break;
    }
    layout.form.botanicalOrganic = intent.botany;
    layout.form.cyberCircuitry = intent.circuitry;
    const float warmth = (intent.warmth - 0.5f) * 2.0f;
    const float patina = (intent.patina - 0.5f) * 2.0f;
    const auto warmTint = [warmth](math::vec3& color) {
        color.r *= 1.0f + 0.12f * warmth;
        color.b *= 1.0f - 0.12f * warmth;
    };
    warmTint(layout.form.timberPrimary); warmTint(layout.form.timberDark);
    warmTint(layout.form.stonePrimary); warmTint(layout.form.sandTint);
    layout.form.stonePrimary *= 1.0f - 0.08f * patina;
    layout.form.sandTint *= 1.0f - 0.05f * patina;
    layout.form.weatheredPatina = std::clamp(layout.form.weatheredPatina + 0.35f * patina, 0.0f, 1.0f);
    layout.lightRig.floorY = intent.floorY;
    layout.forestFieldConfig.clearingCenterXZ = {0.0f, intent.centerZ};
    layout.forestFieldConfig.clearingInnerRadius = 6.2f;
    layout.forestFieldConfig.clearingOuterRadius = 12.0f;
    layout.forestFieldConfig.baseFloorY = intent.floorY;
    layout.forestFieldConfig.valleyRiseHeight = 1.15f;
    const float courtHalfDepth = layout.hallHalfDepth - 0.12f;
    layout.walkableCourt = {0u, {-4.5f, layout.centerZ - courtHalfDepth},
                           {4.5f, layout.centerZ + courtHalfDepth}, layout.floorY};
    const SeedTree seeds(intent.seed);
    // Fixed disjoint pockets: no density-dependent rejection or competition.
    // The full candidate universe is planned before active-rank filtering.
    for (std::uint32_t side = 0; side < 2; ++side) {
        for (std::uint32_t bay = 0; bay < 6; ++bay) {
            const auto id = side * 6 + bay;
            auto rng = seeds.indexed("botanical-candidate", id).stream();
            BotanicalCandidate c;
            c.id = id;
            c.position = {(side ? 1.0f : -1.0f) * (6.05f + rng.range(-0.12f, 0.12f)),
                          intent.floorY, intent.centerZ - 7.9f + bay * 3.15f};
            c.yaw = rng.range(-std::numbers::pi_v<float>, std::numbers::pi_v<float>);
            c.activationRank = seeds.child("candidate-ranks").densityRank(id);
            c.species = bay % 3;
            layout.candidates.push_back(c);
            // Light plan is structural, independent of optional vegetation.
            surfaces::SculpturalEmitter emitter;
            emitter.position = {side ? 7.0f : -7.0f, intent.floorY + 2.8f, c.position.z};
            emitter.linearColor = layout.form.emissiveSecondary;
            emitter.intensity = 0.18f * (intent.emissiveActivity * 2.0f);
            layout.lightRig.bounceEmitters.push_back(emitter);
        }
    }
    const float densityFraction = std::clamp(intent.density * 0.5f, 0.0f, 1.0f);
    const float botanicalFraction = std::clamp(intent.density * intent.botany * 0.5f, 0.0f, 1.0f);
    if (intent.preset != WorldPreset::Forest) {
        const bool hangar = intent.preset == WorldPreset::Hangar;
        const bool mineralRiver = intent.preset == WorldPreset::MineralRiverSanctuary;
        const bool flowSanctuary = intent.preset == WorldPreset::FlowSanctuary;
        const bool flowBridge = intent.preset == WorldPreset::FlowBridge;
        const bool flow = flowSanctuary || flowBridge;
        const bool contemplative = intent.preset == WorldPreset::ContemplativeSanctuary || mineralRiver || flow;
        const unsigned bayCount = contemplative ? 4u : hangar ? 5u : intent.preset == WorldPreset::BioCyber ? 8u : 6u;
        const float length = 2.0f * layout.hallHalfDepth / static_cast<float>(bayCount);
        const float wallHalfThickness = hangar ? 0.12f : 0.09f;
        const SeedTree ranks = seeds.child(
            flowBridge ? "flow-bridge-candidates-v1" :
            flowSanctuary ? "flow-sanctuary-candidates-v1" :
            mineralRiver ? "mineral-river-sanctuary-candidates-v1" :
            contemplative ? "contemplative-sanctuary-candidates-v1" :
            hangar ? "hangar-panel-candidates-v1" : "sanctuary-wall-candidates-v1");
        for (unsigned bay = 0; bay < bayCount; ++bay) {
            const float nearZ = layout.centerZ - layout.hallHalfDepth + static_cast<float>(bay) * length;
            const float centerZ = hangar ? nearZ + length * 0.5f :
                layout.centerZ - layout.hallHalfDepth + (static_cast<float>(bay) + 0.5f) * length;
            for (const int side : {-1, 1}) {
                PreparedWallBay record{};
                record.id = bay * 2u + static_cast<unsigned>(side > 0);
                record.side = side;
                if (flow) {
                    record.motif = 0u;
                } else if (mineralRiver) {
                    // Opposing mineral and river walls, with shared stable motifs per side.
                    record.motif = side < 0 ? 0u : 1u;
                } else if (contemplative) {
                    // Center bays carry the dominant contemplative motifs (0 = EnsoStroke, 1 = PolarRosette);
                    // outer bays carry calm flow/wave motifs (2 = FlowLines) with generous negative space.
                    record.motif = (bay == 1u || bay == 2u) ? (side < 0 ? 0u : 1u) : 2u;
                } else {
                    record.motif = hangar ? 1u : bay % 3u;
                }
                const auto motifSeed = seeds.indexed("panel-motif", record.motif);
                const char* graphTag = nullptr;
                if (flow) {
                    graphTag = "flow-sanctuary-metric-graph-v1";
                } else if (mineralRiver) {
                    graphTag = record.motif == 0u ? "strata-contours-graph-v1" : "flow-lines-graph-v1";
                } else if (contemplative) {
                    graphTag = record.motif == 0u ? "enso-stroke-graph-v1" :
                               record.motif == 1u ? "polar-rosette-graph-v1" : "flow-lines-graph-v1";
                } else {
                    graphTag = record.motif == 0u ? "cellular-graph-v1" :
                               record.motif == 1u ? "circuit-graph-v1" : "mycelium-graph-v1";
                }
                record.patternGraphId = flow
                    ? SeedTree(intent.seed).child("pattern-study-flow-realizations-v1").child(graphTag).key()
                    : motifSeed.child(graphTag).key();
                record.nearZ = nearZ; record.centerZ = centerZ; record.length = length;
                record.activationRank = ranks.densityRank(record.id);
                if (contemplative) {
                    record.enabled = true;
                } else {
                    record.enabled = (record.motif != 1u || intent.circuitry > 0.0f) &&
                                     (record.motif != 2u || intent.botany > 0.0f);
                }
                // Flow reliefs have their own required domain; the shell stays
                // plain and never creates unrelated optional panel motifs.
                record.active = !flow && record.enabled && record.activationRank < densityFraction;
                record.attachment.origin = {side * (layout.hallHalfWidth - wallHalfThickness),
                    layout.floorY + layout.ceilingHeight * 0.5f, centerZ};
                record.attachment.axisU = {0.0f, 0.0f, static_cast<float>(side)};
                record.attachment.axisV = {0.0f, 1.0f, 0.0f};
                record.attachment.normal = {-static_cast<float>(side), 0.0f, 0.0f};
                record.attachment.halfExtent = {length * 0.5f, layout.ceilingHeight * 0.5f};
                layout.wallBays.push_back(record);
            }
        }
        if (mineralRiver && intent.density > 0.0f) {
            // Each signature family keeps one stable anchor at every positive
            // density. Other bays retain the normal ranked activation rule;
            // density zero remains a fully plain structural shell.
            for (const unsigned motif : {0u, 1u}) {
                PreparedWallBay* anchor = nullptr;
                for (auto& bay : layout.wallBays)
                    if (bay.enabled && bay.motif == motif &&
                        (!anchor || bay.activationRank < anchor->activationRank))
                        anchor = &bay;
                if (anchor) anchor->active = true;
            }
        }
        const float x0 = 4.75f, x1 = layout.hallHalfWidth - 0.30f;
        const float z0 = layout.centerZ - layout.hallHalfDepth + 0.30f;
        const float z1 = layout.centerZ + layout.hallHalfDepth - 0.30f;
        const float elevation = layout.floorY - 0.20f;
        layout.basins = {{0u, {-x1, z0}, {-x0, z1}, elevation},
                         {1u, {x0, z0}, {x1, z1}, elevation}};
        const auto gardenSeed = seeds.child("garden");
        for (std::uint32_t i = 0; i < 8u; ++i) {
            const auto rockSeed = gardenSeed.indexed("rock", i);
            auto rng = rockSeed.stream();
            const float side = (i & 1u) ? 1.0f : -1.0f;
            PreparedStone stone{};
            stone.id = i;
            stone.position = {side * ((x0 + x1) * 0.5f + rng.range(-0.25f, 0.25f)),
                elevation, z0 + (z1 - z0) * ((static_cast<float>(i / 2u) + 0.5f) / 4.0f)};
            stone.yaw = rng.range(0.0f, 6.2831853f);
            stone.scale = {rng.range(0.36f, 0.51f), rng.range(0.32f, 0.48f), rng.range(0.34f, 0.50f)};
            stone.activationRank = rockSeed.densityRank(0u);
            stone.selected = stone.activationRank < densityFraction;
            layout.gardenStones.push_back(stone);
            const auto mossSeed = gardenSeed.indexed("stone-moss", i);
            const float mossRank = mossSeed.densityRank(0u);
            layout.mossAnchors.push_back({i, StoneRegion::Garden, MossAttachmentKind::PrototypeTop,
                                          mossRank, stone.selected && mossRank < botanicalFraction});
        }
        for (const auto& candidate : layout.candidates) {
            const float side = candidate.position.x < 0.0f ? -1.0f : 1.0f;
            const bool parentSelected = candidate.activationRank < botanicalFraction;
            for (std::uint32_t child = 0; child < 2u; ++child) {
                PreparedGardenChild plant{};
                plant.id = candidate.id * 2u + child;
                plant.parentCandidateId = candidate.id;
                plant.role = child == 0 ? GardenChildRole::Fern : GardenChildRole::Lotus;
                plant.xz = {candidate.position.x + side * (child == 0 ? 0.25f : -0.20f),
                            candidate.position.z + (child == 0 ? -0.50f : 0.50f)};
                const auto childSeed = gardenSeed.indexed("garden-child", plant.id);
                auto rng = childSeed.stream();
                plant.yaw = rng.range(0.0f, 6.2831853f);
                plant.activationRank = childSeed.densityRank(0u);
                plant.parentSelected = parentSelected;
                plant.selected = parentSelected && plant.activationRank < botanicalFraction;
                layout.gardenChildren.push_back(plant);
            }
        }
    } else {
        const auto forestSeed = seeds.child("forest-clearing-v1");
        const float z0 = layout.centerZ - layout.hallHalfDepth + 0.10f;
        const float z1 = layout.centerZ + layout.hallHalfDepth - 0.10f;
        layout.forestGrounds = {{0u, {-10.0f, z0}, {-4.65f, z1}, 12u, 48u},
                                {1u, {4.65f, z0}, {10.0f, z1}, 12u, 48u}};
        layout.forestClearing = ForestClearingMask{layout.forestFieldConfig.clearingCenterXZ,
            layout.forestFieldConfig.clearingInnerRadius, layout.forestFieldConfig.clearingOuterRadius};
        layout.forestPath = GroundFootprint{0u, layout.walkableCourt.minXZ, layout.walkableCourt.maxXZ};
        for (const auto& candidate : layout.candidates) {
            const math::vec2 treeXZ{candidate.position.x, candidate.position.z};
            layout.forestTrees.push_back({candidate.id, treeXZ, candidate.yaw,
                candidate.activationRank, candidate.activationRank < botanicalFraction});
            const auto rockSeed = forestSeed.indexed("rock", candidate.id);
            auto rng = rockSeed.stream();
            const float side = candidate.position.x < 0.0f ? -1.0f : 1.0f;
            PreparedForestStone stone{};
            stone.id = candidate.id;
            stone.xz = {candidate.position.x + side * (1.5f + rng.range(0.0f, 0.3f)),
                        candidate.position.z + rng.range(-0.5f, 0.5f)};
            stone.yaw = rng.range(0.0f, 6.2831853f);
            stone.scale = {rng.range(0.28f, 0.50f), rng.range(0.22f, 0.40f), rng.range(0.28f, 0.48f)};
            stone.activationRank = rockSeed.densityRank(0u);
            stone.selected = stone.activationRank < densityFraction;
            layout.forestStones.push_back(stone);
            const auto mossSeed = forestSeed.indexed("stone-moss", candidate.id);
            const float mossRank = mossSeed.densityRank(0u);
            layout.mossAnchors.push_back({candidate.id, StoneRegion::Forest, MossAttachmentKind::PrototypeTop,
                                          mossRank, stone.selected && mossRank < botanicalFraction});
            for (std::uint32_t child = 0; child < 2u; ++child) {
                const auto id = candidate.id * 2u + child;
                const auto plantSeed = forestSeed.indexed("undergrowth", id);
                auto plantRng = plantSeed.stream();
                PreparedForestUndergrowth plant{};
                plant.id = id; plant.parentTreeId = candidate.id;
                plant.xz = {candidate.position.x + side * (0.65f + 0.35f * child),
                            candidate.position.z + (child ? 0.65f : -0.65f)};
                plant.yaw = plantRng.range(0.0f, 6.2831853f);
                plant.activationRank = plantSeed.densityRank(0u);
                plant.role = child == 0 ? ForestUndergrowthRole::Fern : ForestUndergrowthRole::Flower;
                layout.forestUndergrowth.push_back(plant);
            }
        }
    }
    layout.semanticSha256 = semanticFingerprint(intent, layout);
    // Every allowance is a fraction of the same immutable whole-world cap.
    plan.domains = {{"court", DomainKind::Court, 10, true},
                    {"architecture", DomainKind::Architecture, 35, true},
                    {"garden", DomainKind::Garden, 45, false}};
    if (intent.preset == WorldPreset::FlowSanctuary) {
        plan.domains.back().allowancePercent = 25;
        plan.domains.push_back({"flow-inserts", DomainKind::FlowInserts, 20, true});
    } else if (intent.preset == WorldPreset::FlowBridge) {
        // This control-room composition does not synthesize the garden domain.
        plan.domains = {{"court", DomainKind::Court, 10, true},
                        {"architecture", DomainKind::Architecture, 60, true},
                        {"flow-inserts", DomainKind::FlowInserts, 20, true}};
    }
    if (intent.starfield) plan.domains.push_back({"sky", DomainKind::Sky, 10, false});
    return plan;
}

CompiledComposition compileComposition(WorldPlan plan, const ISpatialKeepoutField& keepout,
                                        core::TaskGraph* leafWorkers,
                                        surfaces::SurfaceBakeCache* surfaceCache) {
    require(plan.domains.size() <= 8 && !plan.domains.empty(), "invalid domain inventory");
    auto expected = prepareWorldPlan(plan.intent, plan.policy);
    const auto suppliedFingerprint = preparedPlanFingerprint(plan);
    const auto unresolvedFingerprint = preparedPlanFingerprint(expected);
    // A generic field does not attest a distance bound. Current sanctuary host
    // accepts the two built-in true distance fields; reject unknown fields.
    const auto* box = dynamic_cast<const BoxDeckKeepoutField*>(&keepout);
    require(box || dynamic_cast<const EmptyKeepoutField*>(&keepout), "unattested keepout field");
    require(std::isfinite(keepout.deckElevationY()) && keepout.deckElevationY() == plan.layout.floorY,
            "keepout deck elevation differs from prepared floor");
    if (box) {
        const auto& c = box->center();
        const auto& e = box->halfExtents();
        for (unsigned axis = 0; axis < 3; ++axis)
            require(std::isfinite(c[axis]) && std::abs(c[axis]) <= 1000.0f &&
                    std::isfinite(e[axis]) && e[axis] > 0.0f && e[axis] <= 1000.0f,
                    "keepout box exceeds certified numeric range");
    }
    if (expected.intent.preset == WorldPreset::Forest) resolveForestAttachments(expected, keepout, box);
    require(suppliedFingerprint == unresolvedFingerprint ||
            suppliedFingerprint == preparedPlanFingerprint(expected),
            "prepared world plan was modified or is stale for this keepout");
    CompiledComposition out;
    out.plan = std::move(expected);
    out.domains.reserve(out.plan.domains.size());
    std::uint32_t allocated = 0;
    for (const auto& descriptor : out.plan.domains) {
        require(descriptor.allowancePercent <= 100 - allocated, "domain allowances exceed composition cap");
        allocated += descriptor.allowancePercent;
        for (const auto& previous : out.domains)
            require(previous.id != descriptor.id, "duplicate domain identity");
        // Only the host orchestrates domains; worker pool is for leaf bake jobs.
        CompiledWorld world;
        if (isPatternStudy(out.plan.intent.preset)) {
#if MGFX_HAS_PROC2B_PATTERNS && MGFX_HAS_PROC2B_SURFACES && MGFX_HAS_PROC2B_GEOMETRY
            world = synthesizePatternStudy(out.plan, leafWorkers, surfaceCache);
#else
            throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "pattern study capability is not compiled in");
#endif
        } else if (isArchiveStyle(out.plan.intent.preset)) {
            world = synthesizeArchiveStyleDomain(out.plan, descriptor);
        } else {
            world = synthesizeCompositionDomain(out.plan, descriptor, keepout, leafWorkers, surfaceCache);
        }
        if (world.realization) {
            const auto& r = *world.realization;
            require(std::isfinite(r.maxChordError) && r.maxChordError >= 0.0f &&
                    std::isfinite(r.secondaryLeafFraction) && r.secondaryLeafFraction >= 0.0f &&
                    r.secondaryLeafFraction <= 1.0f && r.retryReasons.size() <= 3u,
                    "invalid effective representation");
            for (const auto reason : r.retryReasons)
                require(reason == AdmissionFailure::GeometryBudget || reason == AdmissionFailure::TextureBudget ||
                        reason == AdmissionFailure::InstanceBudget || reason == AdmissionFailure::ObjectBudget ||
                        reason == AdmissionFailure::ScratchBudget,
                        "invalid representation retry reason");
        }
        if (descriptor.required) require(!world.scene.objects.empty(), "required domain emitted no content");
        std::optional<double> clearanceLowerBound;
        std::size_t placementWorkItems = 0;
        if (!world.scene.objects.empty()) {
            PlacementValidationPolicy placement;
            placement.fieldLipschitz = 1.0f;
            // Box SDF uses binary32 subtraction, length and addition. The
            // larger bound covers the admitted coordinate range, including
            // cancellation near a deck translated close to +/-1000 m.
            placement.fieldErrorBound = box ? 0.01f : 0.0f;
            placement.maxDisplacementByObject.assign(world.scene.objects.size(), 0.0f);
            if (out.plan.intent.preset == WorldPreset::ArchiveCyanGrid && descriptor.kind == DomainKind::Sky) {
                const auto layer = archiveStarfieldLayer(descriptor.id);
                require(layer.has_value(), "unsupported archive starfield animation domain");
                // Rigid motion in the presenter uses this same library helper.
                // Prove the entire swept layer, not just its time-zero mesh.
                const float displacement = archiveStarfieldMaxDisplacement(*layer);
                std::fill(placement.maxDisplacementByObject.begin(),
                          placement.maxDisplacementByObject.end(), displacement);
            }
            placement.solidKindByObject.assign(world.scene.objects.size(), PlacementSolidKind::ConservativeBounds);
            if (box) placement.protectedPoint = box->center();
            for (std::size_t objectIndex = 0; objectIndex < world.scene.objects.size(); ++objectIndex) {
                const auto& object = world.scene.objects[objectIndex];
                const bool courtBox = descriptor.kind == DomainKind::Court && object.name == "court_walkable_floor";
                const bool architectureBoxes = descriptor.kind == DomainKind::Architecture &&
                    (object.name == "wall_surface_0" || object.name == "wall_surface_1" ||
                     object.name == "wall_surface_2" || object.name == "wall_surface_3" ||
                     object.name == "masked_breathing_panels" || object.name == "structural_frame" ||
                     object.name == "hangar_plain_bulkheads" || object.name == "hangar_patterned_bulkheads" ||
                     object.name == "hangar_masked_bulkheads" || object.name == "hangar_trusses");
                if (courtBox || architectureBoxes) placement.solidKindByObject[objectIndex] = PlacementSolidKind::BoxGroups;
                const bool sand = descriptor.kind == DomainKind::Garden && object.name == "raked_garden_sand";
                const bool forestGround = descriptor.kind == DomainKind::Architecture &&
                    out.plan.intent.preset == WorldPreset::Forest && object.name == "forest_clearing_banks";
                if (sand || forestGround) {
                    require(object.mesh >= 0 && static_cast<std::size_t>(object.mesh) < world.scene.meshes.size(),
                            "landscape surface has invalid mesh");
                    // The grid attestation describes uninstanced world-space geometry.
                    require(scene::explicitInstanceCount(object) == 0 && identityTransform(object.transform) &&
                            !object.hasSkinning && object.nodePose.nodeIndex == -1,
                            "landscape open-surface transform is not supported");
                    std::vector<GroundFootprint> grids;
                    if (sand) {
                        for (const auto& basin : out.plan.layout.basins)
                            grids.push_back({basin.id, basin.minXZ, basin.maxXZ, 12u, 48u});
                    } else grids = out.plan.layout.forestGrounds;
                    require(matchesHeightfield(world.scene.meshes[static_cast<std::size_t>(object.mesh)], grids, sand),
                            "landscape open-surface topology does not match prepared heightfield");
                    placement.solidKindByObject[objectIndex] = PlacementSolidKind::OpenSurface;
                }
                const auto wind = object.metadata.find("mgfx:wind_sway");
                const bool windEnabled = object.windSway || (wind != object.metadata.end() &&
                    (wind->second == "true" || wind->second == "1"));
                if (!windEnabled) continue;
                require(out.plan.intent.preset == WorldPreset::Forest && descriptor.kind == DomainKind::Garden &&
                    object.name == "forest_undergrowth" && !object.hasSkinning && object.nodePose.nodeIndex == -1 &&
                    object.mesh >= 0 && static_cast<std::size_t>(object.mesh) < world.scene.meshes.size() &&
                    rigidYawTranslation(object.transform), "unsupported successor wind object or transform");
                // Attest the same models placement and rendering consume; rich records
                // take precedence, so shadowed legacy matrices are irrelevant here.
                const std::size_t instanceCount = scene::explicitInstanceCount(object);
                for (std::size_t instance = 0; instance < instanceCount; ++instance) {
                    const auto& model = object.instanceAttributes.empty()
                        ? object.instanceTransforms[instance] : object.instanceAttributes[instance].model;
                    require(rigidYawTranslation(model), "wind instance must use rigid yaw and translation");
                }
                float maxLocalY = 0.0f;
                for (const auto& vertex : world.scene.meshes[static_cast<std::size_t>(object.mesh)].vertices) {
                    require(std::isfinite(vertex.position.y) && vertex.position.y <= 0.6f,
                            "wind foliage exceeds the certified local height");
                    maxLocalY = std::max(maxLocalY, vertex.position.y);
                }
                // The shared vertex shader displaces after model transformation;
                // ViewUniformPacker caps the actual wind-vector norm at 6 m/s.
                // This outward-rounded bound applies to every triangle and instance.
                // SceneDraw's typed wind option does not select travelling gusts.
                const float displacement = math::computeFoliageWindRadiusMargin(
                    maxLocalY, math::kMaxAdmittedWindSpeed, math::FoliageWindMode::SwayOnly);
                require(std::isfinite(displacement), "wind displacement bound is invalid");
                placement.maxDisplacementByObject[objectIndex] = displacement;
            }
            if (descriptor.kind == DomainKind::Court) {
                WalkableFloorExemption exemption;
                exemption.minWorld = {-out.plan.layout.hallHalfWidth, out.plan.layout.floorY - 0.25f,
                    out.plan.layout.centerZ - out.plan.layout.hallHalfDepth};
                exemption.maxWorld = {out.plan.layout.hallHalfWidth, out.plan.layout.floorY + 0.0005f,
                    out.plan.layout.centerZ + out.plan.layout.hallHalfDepth};
                for (std::size_t i = 0; i < world.scene.objects.size(); ++i)
                    if (world.scene.objects[i].name == "court_walkable_floor") exemption.objectIndices.push_back(i);
                placement.walkableFloor = std::move(exemption);
            }
            const auto result = validatePlacement(world.scene, keepout, placement);
            if (result.status != PlacementStatus::Clear) {
                const std::string objectName = result.objectIndex < world.scene.objects.size()
                    ? world.scene.objects[result.objectIndex].name : "<none>";
                throw GenerationAdmissionError(AdmissionFailure::Placement,
                    descriptor.id + ": placement " + placementReasonName(result.reason) + " at object " +
                    std::to_string(result.objectIndex) + " (" + objectName + "), triangle " +
                    std::to_string(result.triangleIndex) + ", work " + std::to_string(result.workItems));
            }
            clearanceLowerBound = result.clearanceLowerBound;
            placementWorkItems = result.workItems;
        }
        out.domains.push_back({descriptor.id, descriptor.kind, std::move(world), true,
                               clearanceLowerBound, placementWorkItems});
    }
    std::vector<const CompiledWorld*> borrowed;
    for (const auto& domain : out.domains) borrowed.push_back(&domain.world);
    out.cost = admitGeneration(out.plan.policy, borrowed);
    LayoutHash hash;
    hash.text("mgfx.proc2b.composition.v2"); hash.text(out.plan.layout.semanticSha256);
    hash.integer(out.domains.size());
    for (const auto& domain : out.domains) {
        hash.text(domain.id); hash.text(domain.world.receipt.contentSha256);
        hash.integer(domain.world.realization.has_value());
        if (domain.world.realization) {
            const auto& r = *domain.world.realization;
            hash.integer(r.secondaryRadialSegments); hash.integer(r.patternTileResolution);
            hash.integer(r.degradationStep); hash.scalar(r.maxChordError);
            hash.scalar(r.secondaryLeafFraction); hash.integer(r.microdetailEnabled);
            hash.integer(r.retryReasons.size());
            for (const auto reason : r.retryReasons) hash.integer(static_cast<std::uint64_t>(reason));
        }
    }
    LayoutHash modules;
    modules.text("mgfx.proc2b.capabilities.v1");
    constexpr std::array<const char*, 12> ids{{"core", "math", "patterns", "surfaces", "geometry", "botany",
        "environment", "worlds", "world-zen-dojo", "world-biocyber", "world-hangar", "world-forest"}};
    constexpr std::array<bool, 12> enabled{{MGFX_HAS_PROC2B_CORE != 0, MGFX_HAS_PROC2B_MATH != 0,
        MGFX_HAS_PROC2B_PATTERNS != 0, MGFX_HAS_PROC2B_SURFACES != 0, MGFX_HAS_PROC2B_GEOMETRY != 0,
        MGFX_HAS_PROC2B_BOTANY != 0, MGFX_HAS_PROC2B_ENVIRONMENT != 0, MGFX_HAS_PROC2B_WORLDS != 0,
        MGFX_HAS_PROC2B_WORLD_ZEN_DOJO != 0, MGFX_HAS_PROC2B_WORLD_BIOCYBER != 0,
        MGFX_HAS_PROC2B_WORLD_HANGAR != 0, MGFX_HAS_PROC2B_WORLD_FOREST != 0}};
    modules.integer(ids.size());
    for (std::size_t i = 0; i < ids.size(); ++i) {
        modules.text(ids[i]); modules.integer(1); modules.integer(enabled[i]);
    }
    out.modulesSha256 = modules.hash.finalizeHex();
    hash.text(out.modulesSha256);
    out.contentSha256 = hash.hash.finalizeHex();
    return out;
}
} // namespace mgfx::procedural2B::worlds
