#pragma once

// Structured Honeycomb / Traditional Japanese *Kumiko* & Lloyd-Relaxed Organic
// Voronoi Cellular Tessellation (`HoneycombVoronoi`) for `mgfx::procedural2B`.
//
// Produces both:
//   1. `math2B::PatternGraph` cellular meshes (deduplicated cell vertices,
//      `PatternEdge` ribs/walls, and `PatternCell` polygons with per-cell
//      stochastic luminance/variation values), ready for `ReliefExtruder` (L1)
//      and `TubeSweeper` (L2).
//   2. Continuous 2D Cellular / *Kumiko* SDF evaluator (`CellularSdfSample2D`)
//      for high-precision L0 PBR / emissive texture baking (`PatternTextureBaker`).

#include <cstdint>
#include <memory>
#include <vector>

#include "mgfx/math/Types.h"
#include "mgfx/procedural2B/core/SeedTree.h"
#include "mgfx/procedural2B/math/PatternGraph.h"

namespace mgfx::procedural2B::patterns {

enum class CellularPatternMode : std::uint8_t {
    AxialHoneycomb  = 0, // Pure flat-top hexagonal honeycomb lattice
    KumikoAsanoha   = 1, // Hexagonal frame + 6-fold Asanoha hemp-leaf star ribs
    KumikoKikko     = 2, // Tortoise-shell nested hexagonal fretwork
    LloydVoronoi    = 3, // Organic Lloyd-relaxed Voronoi cellular stones/veins
};

struct HoneycombVoronoiParams {
    CellularPatternMode mode = CellularPatternMode::KumikoAsanoha;
    math::vec2 domainMin{-1.0f, -1.0f};
    math::vec2 domainMax{ 1.0f,  1.0f};
    bool embedOnXZPlane = false;
    float planeCoord = 0.0f;

    // For Honeycomb / Kumiko modes:
    float hexRadius = 0.22f;
    float ribHalfWidth = 0.014f;

    // For LloydVoronoi mode:
    std::uint32_t voronoiSiteCount = 32u;
    std::uint32_t lloydRelaxationSteps = 3u;
    float activeFraction = 1.0f;
    bool strictGraphContract = false;
    math2B::PatternGraphUnits graphUnits = math2B::PatternGraphUnits::Meters;
};

struct CellularSdfSample2D {
    float ribSignedDistance = 0.0f; // < 0 inside structural rib/wall, > 0 inside open cell
    float cellCenterDistance = 0.0f;
    float cellRandom01 = 0.0f;      // deterministic [0, 1) value per enclosing cell
    std::uint32_t cellId = 0u;
};

struct VoronoiBisector2D {
    math::vec2 mid{0.0f};
    math::vec2 unitDir{1.0f, 0.0f};
};

struct CellularPatternField {
private:
    struct PreparedVoronoi;
    friend CellularPatternField generateHoneycombVoronoi(
        const HoneycombVoronoiParams&, const SeedTree&);

public:
    HoneycombVoronoiParams params{};
    math2B::PatternGraph graph{};
    std::vector<math::vec2> voronoiSites{};
    std::vector<float> siteRandom01{};
    // Legacy derived CSR data. Evaluation uses the current sites, not edits to
    // these vectors. Mutating sites does not rebuild graph or siteRandom01.
    std::vector<std::uint32_t> voronoiBisectorOffsets{};
    std::vector<VoronoiBisector2D> voronoiBisectors{};

    // Opaque immutable factory snapshot. Public only to retain aggregate
    // initialization compatibility; resetting it selects on-demand evaluation.
    std::shared_ptr<const PreparedVoronoi> preparedVoronoi_{};

    // Copy SDF state and share the snapshot; leave graph unchanged and clear
    // the destination's legacy CSR tables, which evaluation does not use.
    void copySdfStateFrom(const CellularPatternField& other);
    [[nodiscard]] CellularSdfSample2D evaluateSdf2D(const math::vec2& p) const noexcept;
};

[[nodiscard]] CellularPatternField generateHoneycombVoronoi(
    const HoneycombVoronoiParams& params,
    const SeedTree& seed);

} // namespace mgfx::procedural2B::patterns
