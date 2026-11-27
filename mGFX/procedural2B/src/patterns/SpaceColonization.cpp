#include "mgfx/procedural2B/patterns/SpaceColonization.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <unordered_map>

#include "mgfx/procedural2B/math/ScalarField2D.h"

namespace mgfx::procedural2B::patterns {
namespace {

// The number of indexed nodes and per-cell occupancy are hard bounded. Dense
// or numerically unsafe inputs retain the exact reference scan instead of
// turning a pathological cell into an unbounded acceleration structure.
constexpr std::size_t kMaxGridNodes = 65'536;
constexpr std::size_t kMaxCellOccupancy = 128;

struct Cell {
    std::int64_t x, y, z;
    bool operator==(const Cell&) const = default;
};
struct CellHash {
    std::size_t operator()(const Cell& c) const noexcept {
        // Unsigned overflow is defined; bucket ordering never determines output.
        auto h = static_cast<std::uint64_t>(c.x) * 0x9e3779b185ebca87ull;
        h ^= static_cast<std::uint64_t>(c.y) * 0xc2b2ae3d27d4eb4full;
        h ^= static_cast<std::uint64_t>(c.z) * 0x165667b19e3779f9ull;
        return static_cast<std::size_t>(h ^ (h >> 32));
    }
};

class NodeGrid {
public:
    explicit NodeGrid(float cellWidth) : m_width(cellWidth) {}

    bool cellFor(const math::vec3& position, Cell& out) const {
        if (!std::isfinite(m_width) || m_width <= 0.0f) return false;
        constexpr double kMaxCoordinate = 281'474'976'710'656.0; // 2^48
        const auto coordinate = [&](float v, std::int64_t& result) {
            const double q = static_cast<double>(v) / static_cast<double>(m_width);
            if (!std::isfinite(q) || std::abs(q) >= kMaxCoordinate) return false;
            result = static_cast<std::int64_t>(std::floor(q));
            return true;
        };
        return coordinate(position.x, out.x) && coordinate(position.y, out.y) &&
               coordinate(position.z, out.z);
    }

    bool insert(const math::vec3& position, std::size_t index) {
        Cell cell{};
        if (index >= kMaxGridNodes || !cellFor(position, cell)) return false;
        auto& entries = m_cells[cell];
        if (entries.size() >= kMaxCellOccupancy) return false;
        entries.push_back(index);
        return true;
    }

    template<class Visitor>
    void visit(const Cell& center, Visitor&& visitor) const {
        // Two-cell padding covers floating-point boundary rounding while the
        // exact legacy squared-distance predicates decide actual membership.
        for (std::int64_t z = -2; z <= 2; ++z)
            for (std::int64_t y = -2; y <= 2; ++y)
                for (std::int64_t x = -2; x <= 2; ++x) {
                    const auto it = m_cells.find({center.x + x, center.y + y, center.z + z});
                    if (it != m_cells.end())
                        for (const auto index : it->second) visitor(index);
                }
    }
private:
    float m_width;
    std::unordered_map<Cell, std::vector<std::size_t>, CellHash> m_cells;
};
} // namespace

math2B::PatternGraph generateSpaceColonization(
    const SpaceColonizationParams& params,
    const SeedTree& seed) {
    math2B::PatternGraph graph;
    const auto solveTopology = [&] {
        if (params.strictForestTopology) {
            const auto result = graph.solveForestTopologyAndMurrayRadii(
                math2B::PatternTopologyKind::RootedForest, params.tipRadius,
                params.murrayExponent, params.maxRootRadius);
            if (!result.valid()) throw std::invalid_argument("space-colonization forest topology rejected");
            if (!graph.declareForestContract(seed.child("space-colonization-graph-v1").key(),
                    math2B::PatternTopologyKind::RootedForest, math2B::PatternGraphUnits::Meters))
                throw std::invalid_argument("space-colonization graph contract rejected");
        } else {
            graph.solveTopologyAndMurrayRadii(params.tipRadius, params.murrayExponent, params.maxRootRadius);
        }
    };

    const float stepLen = std::max(1.0e-3f, params.stepLength);
    const float killR = std::max(stepLen * 1.05f, params.killRadius);
    const float infR = std::max(killR * 1.5f, params.influenceRadius);
    const float killRSq = killR * killR;
    const float infRSq = infR * infR;

    // 1. Generate prefix-stable attractor cloud:
    SeedStream attrStream = seed.child("attractors").stream();
    const SeedTree rankSeed = seed.child("density_rank");
    const float activeFrac = std::clamp(params.activeFraction, 0.05f, 1.0f);

    const math::vec3 center = 0.5f * (params.attractorMin + params.attractorMax);
    const math::vec3 halfExt = glm::max(0.5f * (params.attractorMax - params.attractorMin),
                                        math::vec3(1.0e-4f));

    struct Attractor {
        math::vec3 pos{0.0f};
        bool alive = true;
    };
    std::vector<Attractor> attractors;
    attractors.reserve(params.maxAttractors);

    for (std::uint32_t i = 0; i < params.maxAttractors; ++i) {
        math::vec3 local{0.0f};
        if (params.flattenTo2D) {
            if (params.ellipsoidalCrown) {
                const math::vec2 d = attrStream.unitDisk();
                local = {d.x, d.y, 0.0f};
            } else {
                local = {attrStream.range(-1.0f, 1.0f), attrStream.range(-1.0f, 1.0f), 0.0f};
            }
        } else {
            if (params.ellipsoidalCrown) {
                const math::vec3 u = attrStream.unitSphere();
                const float r = std::cbrt(attrStream.nextFloat01());
                local = u * r;
            } else {
                local = {
                    attrStream.range(-1.0f, 1.0f),
                    attrStream.range(-1.0f, 1.0f),
                    attrStream.range(-1.0f, 1.0f),
                };
            }
        }

        if (rankSeed.densityRank(i) > activeFrac) {
            continue;
        }

        math::vec3 p = center + local * halfExt;
        if (params.flattenTo2D) {
            p.z = center.z;
        }
        if (params.surfaceConstraint) {
            p = params.surfaceConstraint(p);
        }
        attractors.push_back(Attractor{.pos = p, .alive = true});
    }

    // 2. Initialize roots and optional initial trunk leader segments:
    std::vector<math::vec3> roots = params.rootPositions;
    if (roots.empty()) {
        roots.push_back(math::vec3(0.0f));
    }

    math::vec3 initDir = params.initialTrunkDirection;
    if (params.flattenTo2D) initDir.z = 0.0f;
    const float initLen = glm::length(initDir);
    initDir = (initLen > 1.0e-5f) ? (initDir / initLen) : math::vec3(0.0f, 1.0f, 0.0f);

    for (std::size_t rIdx = 0; rIdx < roots.size(); ++rIdx) {
        math::vec3 rootPos = roots[rIdx];
        if (params.flattenTo2D) rootPos.z = center.z;
        if (params.surfaceConstraint) rootPos = params.surfaceConstraint(rootPos);

        std::uint32_t prev = graph.addNode(math2B::PatternNode{
            .position = rootPos,
            .direction = initDir,
            .radius = params.tipRadius,
            .kind = math2B::PatternNodeKind::Root,
        });

        math::vec3 curPos = rootPos;
        for (std::uint32_t s = 0; s < params.trunkPreSteps && graph.nodes.size() < params.maxNodes; ++s) {
            curPos += initDir * stepLen;
            if (params.surfaceConstraint) curPos = params.surfaceConstraint(curPos);
            const std::uint32_t next = graph.addNode(math2B::PatternNode{
                .position = curPos,
                .direction = initDir,
                .radius = params.tipRadius,
                .kind = math2B::PatternNodeKind::BranchInternal,
            });
            (void)graph.addEdge(prev, next, 1.0f, static_cast<std::uint16_t>(rIdx));
            prev = next;
        }
    }

    if (attractors.empty()) {
        solveTopology();
        return graph;
    }

    // 3. Iterative space-colonization growth loop:
    math::vec3 tropism = params.tropismDirection;
    if (params.flattenTo2D) tropism.z = 0.0f;
    if (glm::length(tropism) > 1.0e-5f) {
        tropism = glm::normalize(tropism);
    } else {
        tropism = math::vec3(0.0f);
    }

    const auto curlSeed = static_cast<std::uint32_t>(seed.child("curl").key() & 0xFFFFFFFFu);
    std::vector<math::vec3> accumDir;
    std::vector<std::uint32_t> accumCount;

    const bool accelerated = params.neighborSearch == ColonizationNeighborSearch::SpatialGrid &&
        params.maxNodes <= kMaxGridNodes && graph.nodes.size() <= kMaxGridNodes;
    NodeGrid nodeGrid(infR);
    bool gridReady = accelerated && std::isfinite(infRSq) && infRSq > 0.0f;
    if (gridReady) {
        for (std::size_t i = 0; i < graph.nodes.size(); ++i) {
            if (!nodeGrid.insert(graph.nodes[i].position, i)) {
                gridReady = false;
                break;
            }
        }
    }
    // Local adjacency is bounded by the node limit and preserves edge order.
    std::vector<std::vector<std::uint32_t>> children;
    if (accelerated) {
        children.resize(graph.nodes.size());
        for (const auto& edge : graph.edges) children[edge.from].push_back(edge.to);
    }

    for (std::uint32_t iter = 0; iter < params.maxIterations; ++iter) {
        if (graph.nodes.size() >= params.maxNodes) break;

        const std::size_t nodeCount = graph.nodes.size();
        accumDir.assign(nodeCount, math::vec3(0.0f));
        accumCount.assign(nodeCount, 0u);

        std::size_t aliveCount = 0u;
        for (auto& attr : attractors) {
            if (!attr.alive) continue;

            float bestDistSq = infRSq;
            std::size_t bestNode = std::numeric_limits<std::size_t>::max();

            const auto consider = [&](std::size_t n) {
                if (!attr.alive || n >= nodeCount) return;
                const math::vec3 diff = attr.pos - graph.nodes[n].position;
                const float dSq = glm::dot(diff, diff);
                if (dSq < killRSq) {
                    attr.alive = false;
                    bestNode = std::numeric_limits<std::size_t>::max();
                    return;
                }
                // The reference scans in index order and uses strict less-than.
                // Resolve equal distances by the earliest index regardless of
                // hash/bucket visitation order, without admitting radius ties.
                if (dSq < bestDistSq ||
                    (bestNode < nodeCount && dSq == bestDistSq && n < bestNode)) {
                    bestDistSq = dSq;
                    bestNode = n;
                }
            };
            Cell attrCell{};
            if (gridReady && nodeGrid.cellFor(attr.pos, attrCell)) {
                nodeGrid.visit(attrCell, consider);
            } else {
                for (std::size_t n = 0; n < nodeCount && attr.alive; ++n) consider(n);
            }

            if (!attr.alive) continue;
            ++aliveCount;

            if (bestNode < nodeCount && bestDistSq > 1.0e-10f) {
                accumDir[bestNode] += (attr.pos - graph.nodes[bestNode].position) / std::sqrt(bestDistSq);
                accumCount[bestNode] += 1u;
            }
        }

        if (aliveCount == 0u) break;

        std::uint32_t spawnedThisStep = 0u;
        for (std::size_t n = 0; n < nodeCount && graph.nodes.size() < params.maxNodes; ++n) {
            if (accumCount[n] == 0u) continue;

            math::vec3 dir = accumDir[n] / static_cast<float>(accumCount[n]);
            dir += tropism * params.tropismWeight;

            if (params.curlJitterWeight > 1.0e-4f) {
                const math::vec3 p = graph.nodes[n].position;
                const math::vec2 c = math2B::curlNoise2D(math::vec2(p.x, p.y + p.z) * 1.7f, 2u, curlSeed);
                dir += math::vec3(c.x, c.y, params.flattenTo2D ? 0.0f : (c.x - c.y) * 0.5f) *
                       params.curlJitterWeight;
            }
            if (params.flattenTo2D) dir.z = 0.0f;

            const float len = glm::length(dir);
            if (len <= 1.0e-5f) continue;
            dir /= len;

            math::vec3 nextPos = graph.nodes[n].position + dir * stepLen;
            if (params.flattenTo2D) nextPos.z = center.z;
            if (params.surfaceConstraint) nextPos = params.surfaceConstraint(nextPos);

            // Prevent degenerate duplicate child on identical ray:
            bool duplicate = false;
            const auto checkChild = [&](std::uint32_t child) {
                const math::vec3 existing = graph.nodes[child].position - nextPos;
                if (glm::dot(existing, existing) < (0.20f * stepLen * stepLen)) {
                    duplicate = true;
                }
            };
            if (accelerated) {
                for (const auto child : children[n]) {
                    checkChild(child);
                    if (duplicate) break;
                }
            } else {
                for (const auto& e : graph.edges) {
                    if (e.from == static_cast<std::uint32_t>(n)) checkChild(e.to);
                    if (duplicate) break;
                }
            }
            if (duplicate) continue;

            const std::uint32_t childIdx = graph.addNode(math2B::PatternNode{
                .position = nextPos,
                .direction = dir,
                .radius = params.tipRadius,
                .kind = math2B::PatternNodeKind::Tip,
            });
            (void)graph.addEdge(static_cast<std::uint32_t>(n), childIdx, 1.0f, 0u);
            if (accelerated) {
                children.emplace_back();
                children[n].push_back(childIdx);
                if (gridReady && !nodeGrid.insert(nextPos, childIdx)) gridReady = false;
            }
            ++spawnedThisStep;
        }

        if (spawnedThisStep == 0u) break;
    }

    // Prune attractors within kill radius of newly created nodes on final pass & solve Murray's Law:
    solveTopology();
    return graph;
}

} // namespace mgfx::procedural2B::patterns
