#pragma once

// L1 2.5D Architectural Relief, Chamfered Prism Rib, *Kare-sansui* Raked Gravel
// Terrain & Sculpted Zen Boulder Generator (`ReliefExtruder`) for `mgfx::procedural2B`.

#include <cstdint>
#include <string>

#include "mgfx/math/Types.h"
#include "mgfx/procedural2B/core/SeedTree.h"
#include "mgfx/procedural2B/math/PatternGraph.h"
#include "mgfx/procedural2B/patterns/ZenSandField.h"
#include "mgfx/scene/Scene.h"

namespace mgfx::procedural2B::geometry {

// Builds an axis-aligned 3D architectural box centered at `center` with half-extents
// `halfExtents` and world-scaled planar UVs (`uvPerMeter`).
[[nodiscard]] scene::MeshData buildArchitecturalBox(
    const std::string& name,
    const math::vec3& halfExtents,
    const math::vec3& center = math::vec3(0.0f),
    float uvPerMeter = 0.5f,
    const math::vec4& vertexColor = math::vec4(1.0f));

// Builds a subdivided planar quad panel (ideal for sculptural vertex-baked walls,
// ceilings, Shoji screens, and inlaid floor slabs).
[[nodiscard]] scene::MeshData buildSubdividedPanel(
    const std::string& name,
    const math::vec3& center,
    const math::vec3& axisU,     // half-extent vector along U
    const math::vec3& axisV,     // half-extent vector along V
    std::uint32_t subdivU = 8u,
    std::uint32_t subdivV = 8u,
    math::vec2 uvScale = {1.0f, 1.0f},
    const math::vec4& vertexColor = math::vec4(1.0f));

enum class ReliefJoinMode : std::uint8_t {
    LegacyDisconnectedPrisms = 0, // Disconnected per-edge bars (preserves frozen Room03B / Room03B2 hashes)
    ChamferedMiter           = 1, // Welds degree-2 polyline & closed-loop joints with clamped miter bevels
};

struct GraphExtrudeParams {
    std::string name = "extruded_relief";
    math::vec3 extrusionNormal{0.0f, 0.0f, 1.0f}; // direction ribs protrude out of panel
    float extrusionDepth = 0.024f;
    float widthMultiplier = 1.0f;
    float topBevelShrink = 0.72f; // < 1 produces crisp chamfered trapezoidal profile!
    bool includeViaPads = true;
    bool stampNormalizedArcLengthInUvY = false;
    math::vec4 vertexColor{1.0f};
    ReliefJoinMode joinMode = ReliefJoinMode::LegacyDisconnectedPrisms;
    float maxMiterRatio = 2.2f;
    bool capOpenTerminals = false;
};

// Extrudes 2D/3D `PatternGraph` edges (*Kumiko* wooden fretwork, chamfered circuit
// traces, raised temple carvings, or inlaid L3 glowing ribbons) + annular via pads
// into crisp 3D chamfered prism geometry.
[[nodiscard]] scene::MeshData extrudePatternGraphRelief(
    const math2B::PatternGraph& graph,
    const GraphExtrudeParams& params);

// Tessellates a *Kare-sansui* `ZenSandField` over [minXZ, maxXZ] into a smooth
// 3D raked-gravel basin mesh with exact analytical normals and crest-to-trough AO.
[[nodiscard]] scene::MeshData buildZenSandBasinMesh(
    const std::string& name,
    const patterns::ZenSandField& sandField,
    math::vec2 minXZ,
    math::vec2 maxXZ,
    std::uint32_t subdivisionsX = 72u,
    std::uint32_t subdivisionsZ = 72u,
    float baseElevationY = 0.0f,
    float uvPerMeter = 0.5f);

// Synthesizes a stratified Zen garden *Iwakura* boulder with ridged rock facets
// and a flattened stable seating base at local y == 0.
[[nodiscard]] scene::MeshData buildZenBoulderMesh(
    const std::string& name,
    const math::vec3& radii,
    std::uint32_t latSegments,
    std::uint32_t lonSegments,
    const SeedTree& seed);

} // namespace mgfx::procedural2B::geometry
