#pragma once

// Unified Intermediate Representation (`PatternGraph`) for `mgfx::procedural2B`.
//
// Bridges mathematical pattern generation (`SpaceColonization`, `MyceliumNetwork`,
// `HoneycombVoronoi`, `CircuitRouter`, `PhyllotaxisLSystem`) and multi-modal
// physical realization (`PatternTextureBaker` L0, `ReliefExtruder` L1,
// `TubeSweeper` L2, `LivingMaterialCompiler` L3).
//
// Built-in Solvers & Accelerators:
//   1. Strahler topological stream-order & root-to-tip arc-length solver
//   2. Murray's Law vascular/botanical/energy radius solver:
//        r_parent^alpha = sum_i(r_child_i^alpha)
//   3. 2D Uniform Spatial Grid SDF accelerator: constant-time cell lookup,
//      followed by evaluation of that cell's edges and via pads.

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

#include "mgfx/math/Bounds.h"
#include "mgfx/math/Types.h"

namespace mgfx::procedural2B::math2B {

enum class PatternNodeKind : std::uint8_t {
    Root            = 0,
    BranchInternal  = 1,
    Junction        = 2,
    Tip             = 3,
    ViaPad          = 4,
    AnastomosisLoop = 5,
    OrganAnchor     = 6, // leaf, blossom, bud, or crystal socket
};

struct PatternNode {
    math::vec3 position{0.0f};
    math::vec3 direction{0.0f, 1.0f, 0.0f};
    float radius = 0.01f;
    float arcLengthFromRoot = 0.0f;
    float normalizedArcLength = 0.0f; // in [0, 1] along connected component
    std::uint32_t parentNode = kNoNode;
    std::uint16_t strahlerOrder = 1u;
    std::uint8_t phaseGroup = 0u;     // 0..3 for L3 living phase offset
    PatternNodeKind kind = PatternNodeKind::BranchInternal;

    static constexpr std::uint32_t kNoNode = std::numeric_limits<std::uint32_t>::max();
};

struct PatternEdge {
    std::uint32_t from = 0;
    std::uint32_t to = 0;
    float radiusFrom = 0.01f;
    float radiusTo = 0.01f;
    float flowIntensity = 1.0f; // nutrient flux / bioluminescence / electrical current
    std::uint16_t netId = 0u;
    bool isAnastomosisBridge = false;
};

struct PatternCell {
    math::vec2 centroid{0.0f};
    float inradius = 0.1f;
    std::uint32_t cellId = 0u;
    std::uint8_t phaseGroup = 0u;
    std::vector<math::vec2> polygon; // CCW vertices in 2D domain
};

struct GraphSdfQuery2D {
    float signedDistance = 1.0e6f;       // < 0 inside swept edge/pad, > 0 outside
    float centerlineDistance = 1.0e6f;   // >= 0 distance to nearest edge centerline
    float normalizedArcLength = 0.0f;    // interpolated [0, 1] arc-length at closest point
    float flowIntensity = 0.0f;          // interpolated flow/emission intensity
    std::uint32_t nearestEdge = std::numeric_limits<std::uint32_t>::max();
    bool insideViaRing = false;
};

struct Bounds3D {
    math::vec3 min{0.0f};
    math::vec3 max{0.0f};
};

// Bridges are explicitly excluded from parentage and Murray/Strahler solving.
// They may connect different forest components; no physical transport or
// cross-junction phase rule is implied by the resulting root distances.
enum class PatternTopologyKind : std::uint8_t { RootedForest, ForestWithBridges, CyclicNetwork, PolygonalCells };
enum class PatternGraphUnits : std::uint8_t { Meters, NormalizedSurface };
// IDs are stable for the same generator version, seed and deterministic
// construction order. Changing morphology or filtering may change indices.
struct PatternElementId {
    std::uint64_t graph = 0;
    std::uint32_t index = 0;
};
struct PatternAttachmentFrame {
    math::vec3 origin{0.0f};
    math::vec3 axisU{1.0f, 0.0f, 0.0f};
    math::vec3 axisV{0.0f, 1.0f, 0.0f};
    math::vec3 normal{0.0f, 0.0f, 1.0f};
};
struct PatternForestContract {
    std::uint64_t graphId = 0;
    PatternTopologyKind topology = PatternTopologyKind::RootedForest;
    PatternGraphUnits units = PatternGraphUnits::Meters;
    std::optional<PatternAttachmentFrame> attachment;
    // Root-node index, one per node. Bridges never merge root components.
    std::vector<std::uint32_t> componentRoot;
    std::size_t edgeCount = 0;
};
// Network component IDs use the smallest node index in the undirected
// connected component. Arc/phase values are authored per edge/path: a cyclic
// graph does not imply a unique root distance or a transport solution.
struct PatternNetworkContract {
    std::uint64_t graphId = 0;
    PatternTopologyKind topology = PatternTopologyKind::CyclicNetwork;
    PatternGraphUnits units = PatternGraphUnits::NormalizedSurface;
    std::optional<PatternAttachmentFrame> attachment;
    std::vector<std::uint32_t> componentNode;
    std::size_t edgeCount = 0;
    std::size_t cellCount = 0;
};
enum class ForestTopologyError : std::uint8_t {
    None, WorkLimit, InvalidTopologyKind, InvalidNode, InvalidEdge,
    ParentMismatch, DuplicateParent, ParentCycle, InvalidSolverParameters, NumericOverflow
};
struct ForestTopologyResult {
    ForestTopologyError error = ForestTopologyError::None;
    std::size_t nodeIndex = 0;
    std::size_t edgeIndex = 0;
    std::size_t componentCount = 0;
    std::size_t bridgeCount = 0;
    [[nodiscard]] bool valid() const noexcept { return error == ForestTopologyError::None; }
};

class PatternGraph {
public:
    std::vector<PatternNode> nodes;
    std::vector<PatternEdge> edges;
    std::vector<PatternCell> cells;

    void clear() noexcept;

    [[nodiscard]] std::uint32_t addNode(const PatternNode& node);
    [[nodiscard]] std::uint32_t addEdge(std::uint32_t from,
                                        std::uint32_t to,
                                        float flowIntensity = 1.0f,
                                        std::uint16_t netId = 0u,
                                        bool isAnastomosisBridge = false);

    // Computes root-to-tip arc lengths, normalized arc lengths in [0, 1],
    // Strahler stream orders, and Murray's Law radii:
    //   r_parent^murrayExponent = sum(r_child^murrayExponent)
    // Typical exponents:
    //   - 2.49f : botanical trees & bonsai (Leonardo / Murray structural scaling)
    //   - 3.00f : mycelium & biological fluid transport networks
    //   - 2.00f : area-preserving electrical circuit buses & energy conduits
    void solveTopologyAndMurrayRadii(float tipRadius,
                                     float murrayExponent = 2.49f,
                                     float maxRootRadius = 1.0f);

    // Strict successor path: validates indices, unique tree parentage and
    // acyclicity before mutating anything. Counts bound temporary work. Arc
    // lengths normalize independently per rooted forest component.
    [[nodiscard]] ForestTopologyResult validateForestTopology(
        PatternTopologyKind kind, std::size_t maxNodes = 65'536,
        std::size_t maxEdges = 131'072) const;
    [[nodiscard]] ForestTopologyResult solveForestTopologyAndMurrayRadii(
        PatternTopologyKind kind, float tipRadius, float murrayExponent = 2.49f,
        float maxRootRadius = 1.0f, std::size_t maxNodes = 65'536,
        std::size_t maxEdges = 131'072);

    // Installs a contract only after strict topology and frame validation.
    // Direct edits to public vectors require redeclaration; callers should use
    // validateForestContract before relying on the IDs.
    [[nodiscard]] bool declareForestContract(std::uint64_t graphId, PatternTopologyKind topology,
        PatternGraphUnits units, std::optional<PatternAttachmentFrame> attachment = std::nullopt);
    [[nodiscard]] bool validateForestContract() const;
    [[nodiscard]] const std::optional<PatternForestContract>& forestContract() const noexcept { return m_forestContract; }
    [[nodiscard]] std::optional<PatternElementId> nodeId(std::size_t index) const noexcept;
    [[nodiscard]] std::optional<PatternElementId> edgeId(std::size_t index) const noexcept;
    [[nodiscard]] bool declareNetworkContract(std::uint64_t graphId, PatternTopologyKind topology,
        PatternGraphUnits units, std::optional<PatternAttachmentFrame> attachment = std::nullopt);
    [[nodiscard]] bool validateNetworkContract() const;
    [[nodiscard]] const std::optional<PatternNetworkContract>& networkContract() const noexcept { return m_networkContract; }
    [[nodiscard]] std::optional<PatternElementId> cellId(std::size_t index) const noexcept;

    // Extract connected polyline chains (trunk-first longest paths) ready for
    // `ParallelTransportSpline` / `TubeSweeper` 3D realization without duplicating
    // shared trunk segments!
    [[nodiscard]] std::vector<std::vector<std::uint32_t>> extractSweptChains() const;

    // Build a 2D spatial grid over XY plane (`useXZPlane=false`) or
    // XZ plane (`useXZPlane=true`) for fast L0 texture baking & L1 relief queries.
    // The index snapshots edge and node data. After directly modifying the
    // public nodes or edges, rebuild it before calling querySdf2D; such edits
    // cannot automatically invalidate the index. maxWorkingBytes bounds index
    // payload and construction ranges, excluding graph storage and allocator
    // overhead. Throws std::length_error if the budget or 32-bit index limits
    // cannot represent the graph.
    void buildSpatialIndex2D(math::vec2 domainMin,
                             math::vec2 domainMax,
                             std::uint32_t gridResolution = 48u,
                             bool useXZPlane = false,
                             std::size_t maxWorkingBytes = std::numeric_limits<std::size_t>::max());

    [[nodiscard]] GraphSdfQuery2D querySdf2D(const math::vec2& p) const noexcept;

    [[nodiscard]] Bounds3D computeBounds3D() const noexcept;

private:
    std::optional<PatternForestContract> m_forestContract;
    std::optional<PatternNetworkContract> m_networkContract;
    [[nodiscard]] math::vec2 project2D(const math::vec3& p) const noexcept {
        return m_indexUsesXZ ? math::vec2(p.x, p.z) : math::vec2(p.x, p.y);
    }

    bool m_spatialIndexBuilt = false;
    bool m_indexUsesXZ = false;
    math::vec2 m_gridMin{0.0f};
    math::vec2 m_gridMax{1.0f};
    math::vec2 m_invCellSize{1.0f};
    std::uint32_t m_gridRes = 0u;

    struct PreparedEdge2D {
        math::vec2 a{0.0f};
        math::vec2 ba{0.0f};
        float denom = 0.0f;
        float radiusFrom = 0.0f;
        float radiusTo = 0.0f;
        float maxRadius = 0.0f;
        math::vec2 bmin{0.0f};
        math::vec2 bmax{0.0f};
        float arcFrom = 0.0f;
        float arcTo = 0.0f;
        float flowIntensity = 0.0f;
        bool valid = false;
    };

    std::vector<PreparedEdge2D> m_preparedEdges2D;
    std::vector<std::uint32_t> m_edgeBucketOffsets;
    std::vector<std::uint32_t> m_edgeBucketIndices;
    std::vector<std::uint32_t> m_padBucketOffsets;
    std::vector<std::uint32_t> m_padBucketIndices;
};

} // namespace mgfx::procedural2B::math2B
