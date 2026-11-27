#include "mgfx/procedural2B/math/PatternGraph.h"

#include <algorithm>
#include <cmath>
#include <span>
#include <stdexcept>
#include <utility>

#include "mgfx/procedural2B/math/SdfPrimitives.h"

namespace mgfx::procedural2B::math2B {

void PatternGraph::clear() noexcept {
    nodes.clear();
    edges.clear();
    cells.clear();
    m_forestContract.reset();
    m_networkContract.reset();
    m_spatialIndexBuilt = false;
    m_preparedEdges2D.clear();
    m_edgeBucketOffsets.clear();
    m_edgeBucketIndices.clear();
    m_padBucketOffsets.clear();
    m_padBucketIndices.clear();
}

std::uint32_t PatternGraph::addNode(const PatternNode& node) {
    m_forestContract.reset();
    m_networkContract.reset();
    nodes.push_back(node);
    m_spatialIndexBuilt = false;
    return static_cast<std::uint32_t>(nodes.size() - 1u);
}

std::uint32_t PatternGraph::addEdge(std::uint32_t from,
                                    std::uint32_t to,
                                    float flowIntensity,
                                    std::uint16_t netId,
                                    bool isAnastomosisBridge) {
    if (from >= nodes.size() || to >= nodes.size()) {
        return std::numeric_limits<std::uint32_t>::max();
    }
    m_forestContract.reset();
    m_networkContract.reset();
    PatternEdge e{};
    e.from = from;
    e.to = to;
    e.radiusFrom = nodes[from].radius;
    e.radiusTo = nodes[to].radius;
    e.flowIntensity = flowIntensity;
    e.netId = netId;
    e.isAnastomosisBridge = isAnastomosisBridge;
    if (!isAnastomosisBridge && nodes[to].parentNode == PatternNode::kNoNode && to != from) {
        nodes[to].parentNode = from;
    }
    edges.push_back(e);
    m_spatialIndexBuilt = false;
    return static_cast<std::uint32_t>(edges.size() - 1u);
}

namespace {
bool validAttachment(const PatternAttachmentFrame& f) {
    const auto finite = [](const math::vec3& v) {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    };
    if (!finite(f.origin) || !finite(f.axisU) || !finite(f.axisV) || !finite(f.normal)) return false;
    const glm::dvec3 u(f.axisU), v(f.axisV), n(f.normal);
    constexpr double tolerance = 1.0e-4;
    return std::abs(glm::dot(u, u) - 1.0) <= tolerance &&
           std::abs(glm::dot(v, v) - 1.0) <= tolerance &&
           std::abs(glm::dot(n, n) - 1.0) <= tolerance &&
           std::abs(glm::dot(u, v)) <= tolerance &&
           std::abs(glm::dot(u, n)) <= tolerance &&
           std::abs(glm::dot(v, n)) <= tolerance &&
           glm::dot(glm::cross(u, v), n) >= 1.0 - tolerance;
}
struct CsrChildren {
    std::vector<std::uint32_t> offsets;
    std::vector<std::uint32_t> indices;

    [[nodiscard]] std::span<std::uint32_t> operator[](std::size_t u) noexcept {
        return std::span<std::uint32_t>(indices.data() + offsets[u], offsets[u + 1u] - offsets[u]);
    }
    [[nodiscard]] std::span<const std::uint32_t> operator[](std::size_t u) const noexcept {
        return std::span<const std::uint32_t>(indices.data() + offsets[u], offsets[u + 1u] - offsets[u]);
    }
};

// Builds CSR child adjacency from node parent pointers in ascending child-index order,
// optionally collecting root node indices in ascending order.
[[nodiscard]] CsrChildren buildParentCsr(const std::vector<PatternNode>& nodes,
                                         std::vector<std::uint32_t>* outRoots,
                                         bool strictValidParentsOnly) {
    const std::size_t n = nodes.size();
    CsrChildren csr;
    csr.offsets.assign(n + 1u, 0u);
    std::size_t totalChildren = 0u;
    std::size_t rootCount = 0u;
    for (std::size_t i = 0; i < n; ++i) {
        const std::uint32_t p = nodes[i].parentNode;
        const bool isChild = strictValidParentsOnly
            ? (p != PatternNode::kNoNode)
            : (p != PatternNode::kNoNode && p < n && p != i);
        if (isChild) {
            ++csr.offsets[p];
            ++totalChildren;
        } else {
            ++rootCount;
        }
    }
    std::uint32_t sum = 0u;
    for (std::size_t i = 0; i < n; ++i) {
        const std::uint32_t count = csr.offsets[i];
        csr.offsets[i] = sum;
        sum += count;
    }
    csr.offsets[n] = sum;
    csr.indices.resize(totalChildren);
    if (outRoots != nullptr) {
        outRoots->clear();
        outRoots->reserve(rootCount);
    }
    for (std::size_t i = 0; i < n; ++i) {
        const std::uint32_t p = nodes[i].parentNode;
        const bool isChild = strictValidParentsOnly
            ? (p != PatternNode::kNoNode)
            : (p != PatternNode::kNoNode && p < n && p != i);
        if (isChild) {
            csr.indices[csr.offsets[p]++] = static_cast<std::uint32_t>(i);
        } else if (outRoots != nullptr) {
            outRoots->push_back(static_cast<std::uint32_t>(i));
        }
    }
    for (std::size_t i = n; i > 0u; --i) {
        csr.offsets[i] = csr.offsets[i - 1u];
    }
    csr.offsets[0] = 0u;
    return csr;
}

std::vector<std::uint32_t> forestRoots(const std::vector<PatternNode>& nodes) {
    std::vector<std::uint32_t> roots(nodes.size(), PatternNode::kNoNode);
    std::vector<std::uint32_t> order;
    const CsrChildren children = buildParentCsr(nodes, &order, /*strictValidParentsOnly=*/true);
    order.reserve(nodes.size());
    for (const auto r : order) {
        roots[r] = r;
    }
    for (std::size_t i = 0; i < order.size(); ++i) {
        const auto node = order[i];
        for (const auto child : children[node]) {
            roots[child] = roots[node];
            order.push_back(child);
        }
    }
    return roots;
}
} // namespace

bool PatternGraph::declareForestContract(std::uint64_t graphId, PatternTopologyKind topology,
    PatternGraphUnits units, std::optional<PatternAttachmentFrame> attachment) {
    if ((units != PatternGraphUnits::Meters && units != PatternGraphUnits::NormalizedSurface) ||
        (attachment && !validAttachment(*attachment)) || !validateForestTopology(topology).valid()) return false;
    PatternForestContract contract;
    contract.graphId = graphId;
    contract.topology = topology;
    contract.units = units;
    contract.attachment = std::move(attachment);
    contract.componentRoot = forestRoots(nodes);
    contract.edgeCount = edges.size();
    m_forestContract = std::move(contract);
    m_networkContract.reset();
    return true;
}

bool PatternGraph::validateForestContract() const {
    if (!m_forestContract) return false;
    const auto& c = *m_forestContract;
    return (c.units == PatternGraphUnits::Meters || c.units == PatternGraphUnits::NormalizedSurface) &&
        (!c.attachment || validAttachment(*c.attachment)) && c.edgeCount == edges.size() &&
        c.componentRoot.size() == nodes.size() && validateForestTopology(c.topology).valid() &&
        c.componentRoot == forestRoots(nodes);
}
std::optional<PatternElementId> PatternGraph::nodeId(std::size_t index) const noexcept {
    if (index >= nodes.size()) return std::nullopt;
    if (m_forestContract && m_forestContract->componentRoot.size() == nodes.size())
        return PatternElementId{m_forestContract->graphId, static_cast<std::uint32_t>(index)};
    if (m_networkContract && m_networkContract->componentNode.size() == nodes.size())
        return PatternElementId{m_networkContract->graphId, static_cast<std::uint32_t>(index)};
    return std::nullopt;
}
std::optional<PatternElementId> PatternGraph::edgeId(std::size_t index) const noexcept {
    if (index >= edges.size()) return std::nullopt;
    if (m_forestContract && m_forestContract->edgeCount == edges.size())
        return PatternElementId{m_forestContract->graphId, static_cast<std::uint32_t>(index)};
    if (m_networkContract && m_networkContract->edgeCount == edges.size())
        return PatternElementId{m_networkContract->graphId, static_cast<std::uint32_t>(index)};
    return std::nullopt;
}

namespace {
bool networkComponents(const PatternGraph& graph, PatternTopologyKind topology,
                       std::vector<std::uint32_t>& components) {
    if ((topology != PatternTopologyKind::CyclicNetwork && topology != PatternTopologyKind::PolygonalCells) ||
        graph.nodes.size() > 65'536u || graph.edges.size() > 131'072u || graph.cells.size() > 65'536u ||
        (topology == PatternTopologyKind::CyclicNetwork && !graph.cells.empty())) return false;
    components.resize(graph.nodes.size());
    for (std::size_t i = 0; i < graph.nodes.size(); ++i) {
        const auto& n = graph.nodes[i];
        if (!std::isfinite(n.position.x) || !std::isfinite(n.position.y) || !std::isfinite(n.position.z) ||
            !std::isfinite(n.direction.x) || !std::isfinite(n.direction.y) || !std::isfinite(n.direction.z) ||
            !std::isfinite(n.radius) || n.radius < 0.0f || !std::isfinite(n.arcLengthFromRoot) ||
            !std::isfinite(n.normalizedArcLength) || n.normalizedArcLength < 0.0f ||
            n.normalizedArcLength > 1.0f) return false;
        components[i] = static_cast<std::uint32_t>(i);
    }
    const auto root = [&](std::uint32_t n) {
        auto result = n;
        while (components[result] != result) result = components[result];
        while (components[n] != n) { const auto next = components[n]; components[n] = result; n = next; }
        return result;
    };
    for (const auto& e : graph.edges) {
        if (e.from >= graph.nodes.size() || e.to >= graph.nodes.size() || e.from == e.to ||
            !std::isfinite(e.radiusFrom) || !std::isfinite(e.radiusTo) ||
            e.radiusFrom < 0.0f || e.radiusTo < 0.0f || !std::isfinite(e.flowIntensity)) return false;
        const auto a = root(e.from), b = root(e.to);
        if (a != b) components[std::max(a, b)] = std::min(a, b);
    }
    for (auto& component : components) component = root(component);
    std::size_t points = 0;
    for (const auto& cell : graph.cells) {
        if (cell.polygon.size() < 3u || cell.polygon.size() > 131'072u - points ||
            !std::isfinite(cell.centroid.x) || !std::isfinite(cell.centroid.y) ||
            !std::isfinite(cell.inradius) || cell.inradius < 0.0f) return false;
        points += cell.polygon.size();
        double area = 0.0;
        for (std::size_t i = 0; i < cell.polygon.size(); ++i) {
            const auto& a = cell.polygon[i];
            const auto& b = cell.polygon[(i + 1u) % cell.polygon.size()];
            if (!std::isfinite(a.x) || !std::isfinite(a.y)) return false;
            area += static_cast<double>(a.x) * b.y - static_cast<double>(a.y) * b.x;
        }
        if (!std::isfinite(area) || std::abs(area) <= 1.0e-12) return false;
    }
    return true;
}
} // namespace

bool PatternGraph::declareNetworkContract(std::uint64_t graphId, PatternTopologyKind topology,
    PatternGraphUnits units, std::optional<PatternAttachmentFrame> attachment) {
    PatternNetworkContract contract;
    if ((units != PatternGraphUnits::Meters && units != PatternGraphUnits::NormalizedSurface) ||
        (attachment && !validAttachment(*attachment)) ||
        !networkComponents(*this, topology, contract.componentNode)) return false;
    contract.graphId = graphId; contract.topology = topology; contract.units = units;
    contract.attachment = std::move(attachment); contract.edgeCount = edges.size(); contract.cellCount = cells.size();
    m_networkContract = std::move(contract);
    m_forestContract.reset();
    return true;
}
bool PatternGraph::validateNetworkContract() const {
    if (!m_networkContract) return false;
    const auto& c = *m_networkContract;
    std::vector<std::uint32_t> components;
    return (c.units == PatternGraphUnits::Meters || c.units == PatternGraphUnits::NormalizedSurface) &&
        (!c.attachment || validAttachment(*c.attachment)) && c.edgeCount == edges.size() &&
        c.cellCount == cells.size() && networkComponents(*this, c.topology, components) && components == c.componentNode;
}
std::optional<PatternElementId> PatternGraph::cellId(std::size_t index) const noexcept {
    if (!m_networkContract || index >= cells.size() || m_networkContract->cellCount != cells.size()) return std::nullopt;
    return PatternElementId{m_networkContract->graphId, static_cast<std::uint32_t>(index)};
}

void PatternGraph::solveTopologyAndMurrayRadii(float tipRadius,
                                               float murrayExponent,
                                               float maxRootRadius) {
    if (m_networkContract) throw std::invalid_argument("tree solver cannot run on declared cyclic or polygonal network");
    if (nodes.empty()) return;
    // The solver updates radii and arc lengths captured by prepared edges.
    // Invalidate before mutation, including if a later allocation throws.
    m_spatialIndexBuilt = false;

    const float safeTip = std::max(1.0e-5f, tipRadius);
    const float alpha = std::clamp(murrayExponent, 1.1f, 5.0f);
    const float invAlpha = 1.0f / alpha;

    const std::size_t n = nodes.size();
    std::vector<std::uint32_t> roots;
    const CsrChildren treeChildren = buildParentCsr(nodes, &roots, /*strictValidParentsOnly=*/false);

    // 1. Breadth-first root-to-tip traversal to establish topological order & arc-lengths:
    std::vector<std::uint32_t> bfsOrder;
    bfsOrder.reserve(n);
    std::vector<std::uint8_t> visited(n, 0u);
    float maxArcLen = 0.0f;

    for (const std::uint32_t root : roots) {
        if (visited[root]) continue;
        visited[root] = 1u;
        nodes[root].arcLengthFromRoot = 0.0f;
        std::size_t qHead = bfsOrder.size();
        bfsOrder.push_back(root);
        while (qHead < bfsOrder.size()) {
            const std::uint32_t u = bfsOrder[qHead++];
            for (const std::uint32_t v : treeChildren[u]) {
                if (visited[v]) continue;
                visited[v] = 1u;
                const float segLen = glm::length(nodes[v].position - nodes[u].position);
                nodes[v].arcLengthFromRoot = nodes[u].arcLengthFromRoot + segLen;
                maxArcLen = std::max(maxArcLen, nodes[v].arcLengthFromRoot);
                bfsOrder.push_back(v);
            }
        }
    }
    // Any disconnected cycle-only nodes:
    for (std::size_t i = 0; i < n; ++i) {
        if (!visited[i]) bfsOrder.push_back(static_cast<std::uint32_t>(i));
    }

    const float invMaxArc = (maxArcLen > 1.0e-6f) ? (1.0f / maxArcLen) : 0.0f;
    for (auto& node : nodes) {
        node.normalizedArcLength = std::clamp(node.arcLengthFromRoot * invMaxArc, 0.0f, 1.0f);
    }

    // 2. Reverse bottom-up traversal (tips -> roots) for Strahler order & Murray's Law:
    for (auto it = bfsOrder.rbegin(); it != bfsOrder.rend(); ++it) {
        const std::uint32_t u = *it;
        const auto ch = treeChildren[u];
        if (ch.empty()) {
            nodes[u].strahlerOrder = 1u;
            nodes[u].radius = safeTip;
            if (nodes[u].kind == PatternNodeKind::BranchInternal) {
                nodes[u].kind = PatternNodeKind::Tip;
            }
            continue;
        }

        std::uint16_t maxOrder = 0u;
        std::uint32_t countMax = 0u;
        float sumRAlpha = 0.0f;

        for (const std::uint32_t v : ch) {
            const std::uint16_t ord = nodes[v].strahlerOrder;
            if (ord > maxOrder) {
                maxOrder = ord;
                countMax = 1u;
            } else if (ord == maxOrder) {
                ++countMax;
            }
            sumRAlpha += std::pow(std::max(safeTip, nodes[v].radius), alpha);
        }

        nodes[u].strahlerOrder = (countMax >= 2u)
            ? static_cast<std::uint16_t>(maxOrder + 1u)
            : maxOrder;
        nodes[u].radius = std::clamp(std::pow(sumRAlpha, invAlpha), safeTip, maxRootRadius);
        if (ch.size() >= 2u && nodes[u].kind == PatternNodeKind::BranchInternal) {
            nodes[u].kind = PatternNodeKind::Junction;
        }
    }

    // 3. Synchronize edge endpoint radii:
    for (auto& e : edges) {
        // Legacy callers can supply malformed edges directly; never index out
        // of bounds. The opt-in forest contract below reports these as errors.
        if (e.from >= nodes.size() || e.to >= nodes.size()) continue;
        if (e.isAnastomosisBridge) {
            const float bridgeRad = std::min(nodes[e.from].radius, nodes[e.to].radius) * 0.85f;
            e.radiusFrom = std::max(safeTip, bridgeRad);
            e.radiusTo = e.radiusFrom;
        } else {
            e.radiusFrom = nodes[e.from].radius;
            e.radiusTo = nodes[e.to].radius;
        }
    }
}

ForestTopologyResult PatternGraph::validateForestTopology(
    PatternTopologyKind kind, std::size_t maxNodes, std::size_t maxEdges) const {
    ForestTopologyResult result{};
    if (kind != PatternTopologyKind::RootedForest && kind != PatternTopologyKind::ForestWithBridges) {
        result.error = ForestTopologyError::InvalidTopologyKind;
        return result;
    }
    if (maxNodes > 1'000'000u || maxEdges > 2'000'000u ||
        nodes.size() > maxNodes || edges.size() > maxEdges ||
        nodes.size() > std::numeric_limits<std::uint32_t>::max()) {
        result.error = ForestTopologyError::WorkLimit;
        return result;
    }
    std::vector<std::uint32_t> incoming(nodes.size(), 0u);
    std::vector<std::uint32_t> childOffsets(nodes.size() + 1u, 0u);
    std::vector<std::uint32_t> queue;
    queue.reserve(nodes.size());
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        const auto& node = nodes[i];
        if (!std::isfinite(node.position.x) || !std::isfinite(node.position.y) || !std::isfinite(node.position.z) ||
            !std::isfinite(node.direction.x) || !std::isfinite(node.direction.y) || !std::isfinite(node.direction.z) ||
            !std::isfinite(node.radius) || node.radius < 0.0f ||
            (node.parentNode != PatternNode::kNoNode && (node.parentNode >= nodes.size() || node.parentNode == i))) {
            result.error = ForestTopologyError::InvalidNode; result.nodeIndex = i; return result;
        }
        if (node.parentNode == PatternNode::kNoNode) queue.push_back(static_cast<std::uint32_t>(i));
    }
    result.componentCount = queue.size();
    for (std::size_t i = 0; i < edges.size(); ++i) {
        const auto& edge = edges[i];
        result.edgeIndex = i;
        if (edge.from >= nodes.size() || edge.to >= nodes.size() || edge.from == edge.to ||
            !std::isfinite(edge.radiusFrom) || !std::isfinite(edge.radiusTo) ||
            !std::isfinite(edge.flowIntensity)) {
            result.error = ForestTopologyError::InvalidEdge; return result;
        }
        if (edge.isAnastomosisBridge) {
            if (kind != PatternTopologyKind::ForestWithBridges) {
                result.error = ForestTopologyError::InvalidEdge; return result;
            }
            ++result.bridgeCount;
            continue;
        }
        if (nodes[edge.to].parentNode != edge.from) {
            result.error = ForestTopologyError::ParentMismatch; return result;
        }
        if (++incoming[edge.to] != 1u) {
            result.error = ForestTopologyError::DuplicateParent; return result;
        }
        ++childOffsets[edge.from];
    }
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        if ((nodes[i].parentNode == PatternNode::kNoNode) != (incoming[i] == 0u)) {
            result.error = ForestTopologyError::ParentMismatch; result.nodeIndex = i; return result;
        }
    }
    std::uint32_t childSum = 0u;
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        const std::uint32_t c = childOffsets[i];
        childOffsets[i] = childSum;
        childSum += c;
    }
    childOffsets[nodes.size()] = childSum;
    std::vector<std::uint32_t> childIndices(childSum);
    for (const auto& edge : edges) {
        if (!edge.isAnastomosisBridge) {
            childIndices[childOffsets[edge.from]++] = edge.to;
        }
    }
    for (std::size_t i = nodes.size(); i > 0u; --i) {
        childOffsets[i] = childOffsets[i - 1u];
    }
    childOffsets[0] = 0u;
    for (std::size_t i = 0; i < queue.size(); ++i) {
        const auto u = queue[i];
        for (std::uint32_t k = childOffsets[u]; k < childOffsets[u + 1u]; ++k) {
            queue.push_back(childIndices[k]);
        }
    }
    if (queue.size() != nodes.size()) result.error = ForestTopologyError::ParentCycle;
    return result;
}

ForestTopologyResult PatternGraph::solveForestTopologyAndMurrayRadii(
    PatternTopologyKind kind, float tipRadius, float murrayExponent, float maxRootRadius,
    std::size_t maxNodes, std::size_t maxEdges) {
    if (m_networkContract) return ForestTopologyResult{ForestTopologyError::InvalidTopologyKind};
    auto result = validateForestTopology(kind, maxNodes, maxEdges);
    if (!result.valid()) return result;
    const float tip = std::max(1.0e-5f, tipRadius);
    if (!std::isfinite(tipRadius) || tipRadius < 0.0f || !std::isfinite(murrayExponent) ||
        murrayExponent < 1.1f || murrayExponent > 5.0f || !std::isfinite(maxRootRadius) ||
        maxRootRadius < tip) {
        result.error = ForestTopologyError::InvalidSolverParameters; return result;
    }
    auto solvedNodes = nodes;
    auto solvedEdges = edges;
    std::vector<std::uint32_t> order;
    const CsrChildren children = buildParentCsr(nodes, &order, /*strictValidParentsOnly=*/true);
    std::vector<std::size_t> components(nodes.size(), 0u);
    std::vector<float> maxima;
    order.reserve(nodes.size());
    maxima.reserve(result.componentCount);
    for (const auto r : order) {
        components[r] = maxima.size();
        maxima.push_back(0.0f);
        solvedNodes[r].arcLengthFromRoot = 0.0f;
    }
    for (std::size_t i = 0; i < order.size(); ++i) {
        const auto u = order[i];
        for (const auto v : children[u]) {
            const auto delta = glm::dvec3(nodes[v].position) - glm::dvec3(nodes[u].position);
            const double length = static_cast<double>(solvedNodes[u].arcLengthFromRoot) + glm::length(delta);
            if (!std::isfinite(length) || length > std::numeric_limits<float>::max()) {
                result.error = ForestTopologyError::NumericOverflow; result.nodeIndex = v; return result;
            }
            solvedNodes[v].arcLengthFromRoot = static_cast<float>(length);
            components[v] = components[u];
            maxima[components[v]] = std::max(maxima[components[v]], solvedNodes[v].arcLengthFromRoot);
            order.push_back(v);
        }
    }
    for (std::size_t i = 0; i < solvedNodes.size(); ++i) {
        const float maxArc = maxima[components[i]];
        solvedNodes[i].normalizedArcLength = maxArc > 1.0e-6f
            ? std::clamp(solvedNodes[i].arcLengthFromRoot / maxArc, 0.0f, 1.0f) : 0.0f;
    }
    const double exponent = murrayExponent;
    for (auto it = order.rbegin(); it != order.rend(); ++it) {
        const auto u = *it;
        const auto ch = children[u];
        if (ch.empty()) {
            solvedNodes[u].strahlerOrder = 1u;
            solvedNodes[u].radius = tip;
            if (solvedNodes[u].kind == PatternNodeKind::BranchInternal) solvedNodes[u].kind = PatternNodeKind::Tip;
            continue;
        }
        std::uint16_t maxOrder = 0;
        std::size_t sameOrder = 0;
        double sum = 0.0;
        for (const auto v : ch) {
            const auto orderV = solvedNodes[v].strahlerOrder;
            if (orderV > maxOrder) { maxOrder = orderV; sameOrder = 1; }
            else if (orderV == maxOrder) ++sameOrder;
            sum += std::pow(static_cast<double>(solvedNodes[v].radius), exponent);
        }
        const double radius = std::pow(sum, 1.0 / exponent);
        if (!std::isfinite(radius) || (sameOrder >= 2 && maxOrder == std::numeric_limits<std::uint16_t>::max())) {
            result.error = ForestTopologyError::NumericOverflow; result.nodeIndex = u; return result;
        }
        solvedNodes[u].strahlerOrder = static_cast<std::uint16_t>(maxOrder + (sameOrder >= 2 ? 1 : 0));
        solvedNodes[u].radius = static_cast<float>(std::clamp(radius, static_cast<double>(tip), static_cast<double>(maxRootRadius)));
        if (ch.size() >= 2u && solvedNodes[u].kind == PatternNodeKind::BranchInternal)
            solvedNodes[u].kind = PatternNodeKind::Junction;
    }
    for (auto& edge : solvedEdges) {
        if (edge.isAnastomosisBridge) {
            edge.radiusFrom = edge.radiusTo = std::max(tip,
                std::min(solvedNodes[edge.from].radius, solvedNodes[edge.to].radius) * 0.85f);
        } else {
            edge.radiusFrom = solvedNodes[edge.from].radius;
            edge.radiusTo = solvedNodes[edge.to].radius;
        }
    }
    nodes.swap(solvedNodes);
    edges.swap(solvedEdges);
    m_spatialIndexBuilt = false;
    return result;
}

std::vector<std::vector<std::uint32_t>> PatternGraph::extractSweptChains() const {
    std::vector<std::vector<std::uint32_t>> chains;
    if (nodes.empty() || edges.empty()) return chains;

    const std::size_t n = nodes.size();
    std::vector<std::uint32_t> roots;
    CsrChildren treeChildren = buildParentCsr(nodes, &roots, /*strictValidParentsOnly=*/false);

    // Sort children at each junction by descending radius (primary continuation first):
    for (std::size_t u = 0; u < n; ++u) {
        auto ch = treeChildren[u];
        if (ch.size() > 1u) {
            std::sort(ch.begin(), ch.end(), [&](std::uint32_t a, std::uint32_t b) {
                if (std::abs(nodes[a].radius - nodes[b].radius) > 1.0e-6f) {
                    return nodes[a].radius > nodes[b].radius;
                }
                return nodes[a].strahlerOrder > nodes[b].strahlerOrder;
            });
        }
    }

    // Decompose tree into maximal primary-continuation chains starting at each root
    // and each secondary branch off a junction:
    std::vector<std::uint8_t> visited(n, 0u);
    auto traceChain = [&](std::uint32_t startNode, std::uint32_t optionalParent) {
        std::vector<std::uint32_t> chain;
        if (optionalParent != PatternNode::kNoNode) {
            chain.push_back(optionalParent);
        }
        std::uint32_t curr = startNode;
        while (curr != PatternNode::kNoNode && !visited[curr]) {
            visited[curr] = 1u;
            chain.push_back(curr);
            const auto ch = treeChildren[curr];
            if (ch.empty()) break;
            curr = ch.front(); // continue along dominant branch
        }
        if (chain.size() >= 2u) {
            chains.push_back(std::move(chain));
        }
    };

    std::vector<std::uint32_t> subQ;
    for (const std::uint32_t r : roots) {
        if (treeChildren[r].empty() || visited[r]) continue;
        const std::size_t before = chains.size();
        traceChain(r, PatternNode::kNoNode);
        if (chains.size() > before) {
            // Queue secondary branches off every node along the newly traced chain:
            // traceChain can reallocate chains, so keep its index and fetch
            // each node by value instead of holding a reference or a copy.
            const std::size_t mainChainIndex = chains.size() - 1u;
            for (std::size_t i = 0; i < chains[mainChainIndex].size(); ++i) {
                const std::uint32_t u = chains[mainChainIndex][i];
                const auto chU = treeChildren[u];
                for (std::size_t k = 1u; k < chU.size(); ++k) {
                    const std::uint32_t sec = chU[k];
                    if (!visited[sec]) {
                        traceChain(sec, u);
                        // Also check deeper junctions inside `sec` via reusable flat queue:
                        subQ.clear();
                        for (const std::uint32_t w : chains.back()) {
                            if (w != u) subQ.push_back(w);
                        }
                        for (std::size_t qHead = 0u; qHead < subQ.size(); ++qHead) {
                            const std::uint32_t w = subQ[qHead];
                            const auto chW = treeChildren[w];
                            for (std::size_t m = 1u; m < chW.size(); ++m) {
                                const std::uint32_t subSec = chW[m];
                                if (!visited[subSec]) {
                                    traceChain(subSec, w);
                                    for (const std::uint32_t z : chains.back()) {
                                        if (z != w) subQ.push_back(z);
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    // Append any anastomosis loop-bridge edges as 2-point chains:
    for (const auto& e : edges) {
        if (e.isAnastomosisBridge && e.from < n && e.to < n) {
            chains.push_back({e.from, e.to});
        }
    }

    return chains;
}

void PatternGraph::buildSpatialIndex2D(math::vec2 domainMin,
                                       math::vec2 domainMax,
                                       std::uint32_t gridResolution,
                                       bool useXZPlane,
                                       std::size_t maxWorkingBytes) {
    // A failed rebuild must not leave a partially replaced index queryable.
    m_spatialIndexBuilt = false;
    constexpr auto maxRef = std::numeric_limits<std::uint32_t>::max();
    if (nodes.size() > maxRef || edges.size() > maxRef)
        throw std::length_error("2D spatial index node or edge count exceeds 32-bit references");
    // Discard old index capacity before charging the new index's payload.
    std::vector<PreparedEdge2D>().swap(m_preparedEdges2D);
    std::vector<std::uint32_t>().swap(m_edgeBucketOffsets);
    std::vector<std::uint32_t>().swap(m_edgeBucketIndices);
    std::vector<std::uint32_t>().swap(m_padBucketOffsets);
    std::vector<std::uint32_t>().swap(m_padBucketIndices);
    m_indexUsesXZ = useXZPlane;
    m_gridRes = std::clamp(gridResolution, 4u, 256u);
    m_gridMin = glm::min(domainMin, domainMax);
    m_gridMax = glm::max(domainMin, domainMax);
    const math::vec2 span = glm::max(m_gridMax - m_gridMin, math::vec2(1.0e-4f));
    m_invCellSize = math::vec2(static_cast<float>(m_gridRes)) / span;

    struct CellRange16 {
        std::uint16_t x0 = 0u;
        std::uint16_t x1 = 0u;
        std::uint16_t y0 = 0u;
        std::uint16_t y1 = 0u;
    };
    struct PadRange {
        std::uint32_t nodeIdx = 0u;
        CellRange16 range{};
    };
    const std::size_t bucketCount = static_cast<std::size_t>(m_gridRes) * m_gridRes;
    std::size_t padCount = 0u;
    for (const auto& node : nodes)
        if (node.kind == PatternNodeKind::ViaPad || node.kind == PatternNodeKind::OrganAnchor) ++padCount;
    std::size_t workingBytes = 0u;
    const auto charge = [&](std::size_t count, std::size_t elementSize) {
        if (count > (maxWorkingBytes - workingBytes) / elementSize)
            throw std::length_error("2D spatial index working storage exceeds limit");
        workingBytes += count * elementSize;
    };
    charge(edges.size(), sizeof(PreparedEdge2D));
    charge(2u * (bucketCount + 1u), sizeof(std::uint32_t));
    charge(edges.size(), sizeof(CellRange16));
    charge(padCount, sizeof(PadRange));
    m_preparedEdges2D.assign(edges.size(), PreparedEdge2D{});
    m_edgeBucketOffsets.assign(bucketCount + 1u, 0u);
    m_padBucketOffsets.assign(bucketCount + 1u, 0u);

    float maxFeatureRadius = 0.02f;
    for (const auto& e : edges) {
        maxFeatureRadius = std::max({maxFeatureRadius, e.radiusFrom, e.radiusTo});
    }
    for (const auto& nd : nodes) {
        if (nd.kind == PatternNodeKind::ViaPad || nd.kind == PatternNodeKind::OrganAnchor) {
            maxFeatureRadius = std::max(maxFeatureRadius, nd.radius * 1.5f);
        }
    }
    // Include influence halo margin around every edge/pad so SDF gradients stay continuous:
    const math::vec2 margin = (span / static_cast<float>(m_gridRes)) * 1.25f +
                              math::vec2(maxFeatureRadius * 2.5f);

    auto clampCell = [&](float coord, float minC, float invS) -> std::int32_t {
        const float f = std::floor((coord - minC) * invS);
        return std::clamp(static_cast<std::int32_t>(f), 0, static_cast<std::int32_t>(m_gridRes) - 1);
    };

    std::vector<CellRange16> edgeRanges(edges.size());
    std::size_t totalEdgeRefs = 0u;

    for (std::uint32_t ei = 0; ei < edges.size(); ++ei) {
        const auto& e = edges[ei];
        if (e.from >= nodes.size() || e.to >= nodes.size()) continue;
        const math::vec2 a = project2D(nodes[e.from].position);
        const math::vec2 b = project2D(nodes[e.to].position);
        const math::vec2 ba = b - a;
        const math::vec2 segMin = glm::min(a, b);
        const math::vec2 segMax = glm::max(a, b);
        m_preparedEdges2D[ei] = PreparedEdge2D{
            .a = a,
            .ba = ba,
            .denom = glm::dot(ba, ba),
            .radiusFrom = e.radiusFrom,
            .radiusTo = e.radiusTo,
            .maxRadius = std::max(e.radiusFrom, e.radiusTo),
            .bmin = segMin,
            .bmax = segMax,
            .arcFrom = nodes[e.from].normalizedArcLength,
            .arcTo = nodes[e.to].normalizedArcLength,
            .flowIntensity = e.flowIntensity,
            .valid = true,
        };

        const math::vec2 bmin = segMin - margin;
        const math::vec2 bmax = segMax + margin;
        const std::int32_t x0 = clampCell(bmin.x, m_gridMin.x, m_invCellSize.x);
        const std::int32_t x1 = clampCell(bmax.x, m_gridMin.x, m_invCellSize.x);
        const std::int32_t y0 = clampCell(bmin.y, m_gridMin.y, m_invCellSize.y);
        const std::int32_t y1 = clampCell(bmax.y, m_gridMin.y, m_invCellSize.y);
        edgeRanges[ei] = {
            static_cast<std::uint16_t>(x0),
            static_cast<std::uint16_t>(x1),
            static_cast<std::uint16_t>(y0),
            static_cast<std::uint16_t>(y1),
        };
        const auto refs = static_cast<std::size_t>(x1 - x0 + 1) *
                          static_cast<std::size_t>(y1 - y0 + 1);
        if (refs > static_cast<std::size_t>(maxRef) - totalEdgeRefs)
            throw std::length_error("2D spatial index edge references exceed 32-bit offsets");
        charge(refs, sizeof(std::uint32_t));
        totalEdgeRefs += refs;
        for (std::int32_t cy = y0; cy <= y1; ++cy) {
            const std::size_t row = static_cast<std::size_t>(cy) * m_gridRes;
            for (std::int32_t cx = x0; cx <= x1; ++cx) {
                ++m_edgeBucketOffsets[row + static_cast<std::size_t>(cx)];
            }
        }
    }

    std::vector<PadRange> padRanges;
    padRanges.reserve(padCount);
    std::size_t totalPadRefs = 0u;
    for (std::uint32_t ni = 0; ni < nodes.size(); ++ni) {
        const auto& nd = nodes[ni];
        if (nd.kind != PatternNodeKind::ViaPad && nd.kind != PatternNodeKind::OrganAnchor) {
            continue;
        }
        const math::vec2 c = project2D(nd.position);
        const math::vec2 bmin = c - margin;
        const math::vec2 bmax = c + margin;
        const std::int32_t x0 = clampCell(bmin.x, m_gridMin.x, m_invCellSize.x);
        const std::int32_t x1 = clampCell(bmax.x, m_gridMin.x, m_invCellSize.x);
        const std::int32_t y0 = clampCell(bmin.y, m_gridMin.y, m_invCellSize.y);
        const std::int32_t y1 = clampCell(bmax.y, m_gridMin.y, m_invCellSize.y);
        padRanges.push_back(PadRange{
            .nodeIdx = ni,
            .range = {
                static_cast<std::uint16_t>(x0),
                static_cast<std::uint16_t>(x1),
                static_cast<std::uint16_t>(y0),
                static_cast<std::uint16_t>(y1),
            },
        });
        const auto refs = static_cast<std::size_t>(x1 - x0 + 1) *
                          static_cast<std::size_t>(y1 - y0 + 1);
        if (refs > static_cast<std::size_t>(maxRef) - totalPadRefs)
            throw std::length_error("2D spatial index pad references exceed 32-bit offsets");
        charge(refs, sizeof(std::uint32_t));
        totalPadRefs += refs;
        for (std::int32_t cy = y0; cy <= y1; ++cy) {
            const std::size_t row = static_cast<std::size_t>(cy) * m_gridRes;
            for (std::int32_t cx = x0; cx <= x1; ++cx) {
                ++m_padBucketOffsets[row + static_cast<std::size_t>(cx)];
            }
        }
    }

    // All edge and pad references have been counted and charged before
    // allocating either index array.
    std::uint32_t prefix = 0u;
    for (std::size_t b = 0; b < bucketCount; ++b) {
        const std::uint32_t count = m_edgeBucketOffsets[b];
        m_edgeBucketOffsets[b] = prefix;
        if (count > maxRef - prefix)
            throw std::length_error("2D spatial index edge offsets overflow");
        prefix += count;
    }
    m_edgeBucketOffsets[bucketCount] = prefix;
    std::uint32_t padPrefix = 0u;
    for (std::size_t b = 0; b < bucketCount; ++b) {
        const std::uint32_t count = m_padBucketOffsets[b];
        m_padBucketOffsets[b] = padPrefix;
        if (count > maxRef - padPrefix)
            throw std::length_error("2D spatial index pad offsets overflow");
        padPrefix += count;
    }
    m_padBucketOffsets[bucketCount] = padPrefix;
    m_edgeBucketIndices.resize(totalEdgeRefs);
    m_padBucketIndices.resize(totalPadRefs);

    for (std::uint32_t ei = 0; ei < edges.size(); ++ei) {
        if (!m_preparedEdges2D[ei].valid) continue;
        const auto& r = edgeRanges[ei];
        for (std::uint16_t cy = r.y0; cy <= r.y1; ++cy) {
            const std::size_t row = static_cast<std::size_t>(cy) * m_gridRes;
            for (std::uint16_t cx = r.x0; cx <= r.x1; ++cx) {
                m_edgeBucketIndices[m_edgeBucketOffsets[row + cx]++] = ei;
            }
        }
    }
    for (std::size_t b = bucketCount; b > 0u; --b) {
        m_edgeBucketOffsets[b] = m_edgeBucketOffsets[b - 1u];
    }
    m_edgeBucketOffsets[0] = 0u;

    for (const auto& pr : padRanges) {
        for (std::uint16_t cy = pr.range.y0; cy <= pr.range.y1; ++cy) {
            const std::size_t row = static_cast<std::size_t>(cy) * m_gridRes;
            for (std::uint16_t cx = pr.range.x0; cx <= pr.range.x1; ++cx) {
                m_padBucketIndices[m_padBucketOffsets[row + cx]++] = pr.nodeIdx;
            }
        }
    }
    for (std::size_t b = bucketCount; b > 0u; --b) {
        m_padBucketOffsets[b] = m_padBucketOffsets[b - 1u];
    }
    m_padBucketOffsets[0] = 0u;

    m_spatialIndexBuilt = true;
}

GraphSdfQuery2D PatternGraph::querySdf2D(const math::vec2& p) const noexcept {
    GraphSdfQuery2D out{};
    if (nodes.empty()) return out;

    auto evalPad = [&](std::uint32_t ni) {
        if (ni >= nodes.size()) return;
        const auto& nd = nodes[ni];
        const math::vec2 c = project2D(nd.position);
        const float dist = glm::length(p - c);
        // Annular via ring pad (outer radius nd.radius, drill hole 0.42 * nd.radius):
        const float ringSd = std::max(dist - nd.radius, nd.radius * 0.42f - dist);
        if (ringSd < out.signedDistance) {
            out.signedDistance = ringSd;
            out.centerlineDistance = std::abs(dist - nd.radius * 0.71f);
            out.normalizedArcLength = nd.normalizedArcLength;
            out.flowIntensity = 1.0f;
            out.insideViaRing = (ringSd <= 0.0f);
        }
    };

    if (m_spatialIndexBuilt && m_gridRes > 0u && m_preparedEdges2D.size() == edges.size()) {
        const auto cx = std::clamp(
            static_cast<std::int32_t>(std::floor((p.x - m_gridMin.x) * m_invCellSize.x)),
            0, static_cast<std::int32_t>(m_gridRes) - 1);
        const auto cy = std::clamp(
            static_cast<std::int32_t>(std::floor((p.y - m_gridMin.y) * m_invCellSize.y)),
            0, static_cast<std::int32_t>(m_gridRes) - 1);
        const std::size_t bucket =
            static_cast<std::size_t>(cy) * m_gridRes + static_cast<std::size_t>(cx);

        const std::uint32_t eBegin = m_edgeBucketOffsets[bucket];
        const std::uint32_t eEnd = m_edgeBucketOffsets[bucket + 1u];
        for (std::uint32_t idx = eBegin; idx < eEnd; ++idx) {
            const std::uint32_t ei = m_edgeBucketIndices[idx];
            const auto& pe = m_preparedEdges2D[ei];
            if (!pe.valid) continue;
            // Evaluate every candidate in bucket order. A geometric AABB bound
            // cannot safely prune the rounded segment calculation at all scales.
            const math::vec2 pa = p - pe.a;
            const float t = (pe.denom > 1.0e-12f)
                ? std::clamp(glm::dot(pa, pe.ba) / pe.denom, 0.0f, 1.0f)
                : 0.0f;
            const float dist = glm::length(pa - pe.ba * t);
            const float r = glm::mix(pe.radiusFrom, pe.radiusTo, t);
            const float sd = dist - r;
            if (sd < out.signedDistance) {
                out.signedDistance = sd;
                out.centerlineDistance = dist;
                out.normalizedArcLength = glm::mix(pe.arcFrom, pe.arcTo, t);
                out.flowIntensity = pe.flowIntensity;
                out.nearestEdge = ei;
            }
        }

        const std::uint32_t pBegin = m_padBucketOffsets[bucket];
        const std::uint32_t pEnd = m_padBucketOffsets[bucket + 1u];
        for (std::uint32_t idx = pBegin; idx < pEnd; ++idx) {
            evalPad(m_padBucketIndices[idx]);
        }
    } else {
        auto evalEdgeFallback = [&](std::uint32_t ei) {
            if (ei >= edges.size()) return;
            const auto& e = edges[ei];
            if (e.from >= nodes.size() || e.to >= nodes.size()) return;
            const math::vec2 a = project2D(nodes[e.from].position);
            const math::vec2 b = project2D(nodes[e.to].position);
            const SegmentProjection seg = sdfSegment2D(p, a, b);
            const float r = glm::mix(e.radiusFrom, e.radiusTo, seg.t);
            const float sd = seg.distance - r;
            if (sd < out.signedDistance) {
                out.signedDistance = sd;
                out.centerlineDistance = seg.distance;
                out.normalizedArcLength = glm::mix(
                    nodes[e.from].normalizedArcLength,
                    nodes[e.to].normalizedArcLength,
                    seg.t);
                out.flowIntensity = e.flowIntensity;
                out.nearestEdge = ei;
            }
        };
        for (std::uint32_t ei = 0; ei < edges.size(); ++ei) {
            evalEdgeFallback(ei);
        }
        for (std::uint32_t ni = 0; ni < nodes.size(); ++ni) {
            if (nodes[ni].kind == PatternNodeKind::ViaPad ||
                nodes[ni].kind == PatternNodeKind::OrganAnchor) {
                evalPad(ni);
            }
        }
    }

    return out;
}

Bounds3D PatternGraph::computeBounds3D() const noexcept {
    Bounds3D box{};
    if (nodes.empty()) {
        box.min = math::vec3(0.0f);
        box.max = math::vec3(0.0f);
        return box;
    }
    box.min = math::vec3(std::numeric_limits<float>::max());
    box.max = math::vec3(std::numeric_limits<float>::lowest());
    for (const auto& nd : nodes) {
        const math::vec3 r(std::max(0.0f, nd.radius));
        box.min = glm::min(box.min, nd.position - r);
        box.max = glm::max(box.max, nd.position + r);
    }
    return box;
}

} // namespace mgfx::procedural2B::math2B
