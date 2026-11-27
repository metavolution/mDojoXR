#include "mgfx/procedural2B/patterns/PathGraphBridge.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <stdexcept>
#include <utility>

namespace mgfx::procedural2B::patterns {
namespace {

constexpr std::size_t kHardGraphNodes = 65'536u;

std::unexpected<PatternGenerationError> fail(PatternGenerationFailure reason, const char* message) {
    return std::unexpected(PatternGenerationError{reason, message});
}

} // namespace

std::expected<math2B::PatternGraph, PatternGenerationError>
lowerPathsToPatternGraph(std::span<const math2B::SampledPath2D> paths,
                         const PathGraphLoweringParams& params,
                         const PatternGenerationLimits& limits) {
    if (paths.empty() || !std::isfinite(params.planeCoord) ||
        !std::isfinite(params.radiusScale) || !(params.radiusScale > 0.0f) || params.radiusScale > 100.0f ||
        !std::isfinite(params.flowIntensity) || params.flowIntensity < 0.0f || params.flowIntensity > 100.0f) {
        return fail(PatternGenerationFailure::InvalidInput, "invalid path-to-graph lowering parameters");
    }

    const math2B::PatternDomain2D domain = paths.front().domain;
    if (!domain.valid()) {
        return fail(PatternGenerationFailure::InvalidInput, "invalid path domain for graph lowering");
    }

    std::uint64_t totalNodes = 0u;
    std::uint64_t totalEdges = 0u;
    for (const auto& path : paths) {
        if (path.domain.min != domain.min || path.domain.max != domain.max ||
            path.samples.size() < 2u || (path.closed && path.samples.size() < 3u)) {
            return fail(PatternGenerationFailure::InvalidInput, "inconsistent or degenerate path for graph lowering");
        }
        for (const auto& sample : path.samples) {
            if (!std::isfinite(sample.position.x) || !std::isfinite(sample.position.y) ||
                !std::isfinite(sample.halfWidth) || sample.halfWidth < 0.0f ||
                !std::isfinite(sample.arcLength) || sample.arcLength < 0.0f) {
                return fail(PatternGenerationFailure::InvalidInput, "non-finite path sample in graph lowering");
            }
        }
        totalNodes += path.samples.size();
        totalEdges += path.closed ? path.samples.size() : (path.samples.size() - 1u);
    }

    if (totalNodes > kHardGraphNodes || totalNodes > limits.maxPathSamples * 4ull) {
        return fail(PatternGenerationFailure::OutputLimit, "path-to-graph node count exceeds limit");
    }
    if (totalNodes + totalEdges > limits.maxWorkUnits) {
        return fail(PatternGenerationFailure::WorkLimit, "path-to-graph work exceeds limit");
    }
    const std::uint64_t bytes =
        totalNodes * sizeof(math2B::PatternNode) +
        totalEdges * sizeof(math2B::PatternEdge);
    if (bytes > limits.maxWorkingBytes) {
        return fail(PatternGenerationFailure::ScratchLimit, "path-to-graph storage exceeds limit");
    }

    math2B::PatternGraph graph{};
    graph.nodes.reserve(static_cast<std::size_t>(totalNodes));
    graph.edges.reserve(static_cast<std::size_t>(totalEdges));

    const auto to3D = [&](math::vec2 p) noexcept -> math::vec3 {
        return params.embedOnXZPlane
            ? math::vec3(p.x, params.planeCoord, p.y)
            : math::vec3(p.x, p.y, params.planeCoord);
    };

    for (std::size_t pathIdx = 0u; pathIdx < paths.size(); ++pathIdx) {
        const auto& path = paths[pathIdx];
        const std::size_t n = path.samples.size();
        const auto baseNode = static_cast<std::uint32_t>(graph.nodes.size());

        // Compute true total arc length (including closing segment if closed) without heap allocation:
        float totalArc = 0.0f;
        for (std::size_t i = 1u; i < n; ++i) {
            totalArc += glm::length(path.samples[i].position - path.samples[i - 1u].position);
        }
        float loopArc = totalArc;
        if (path.closed) {
            loopArc += glm::length(path.samples.front().position - path.samples.back().position);
        }
        const float invTotalArc = (loopArc > 1.0e-6f) ? (1.0f / loopArc) : 0.0f;

        float runningArc = 0.0f;
        for (std::size_t i = 0u; i < n; ++i) {
            if (i > 0u) {
                runningArc += glm::length(path.samples[i].position - path.samples[i - 1u].position);
            }
            const std::size_t prevIdx = (i == 0u) ? (path.closed ? n - 1u : 0u) : (i - 1u);
            const std::size_t nextIdx = (i + 1u == n) ? (path.closed ? 0u : n - 1u) : (i + 1u);
            const math::vec3 pCurr = to3D(path.samples[i].position);
            const math::vec3 pPrev = to3D(path.samples[prevIdx].position);
            const math::vec3 pNext = to3D(path.samples[nextIdx].position);
            math::vec3 tang = pNext - pPrev;
            const float tangLen = glm::length(tang);
            tang = (tangLen > 1.0e-6f)
                ? (tang / tangLen)
                : (params.embedOnXZPlane ? math::vec3(1.0f, 0.0f, 0.0f) : math::vec3(0.0f, 1.0f, 0.0f));

            math2B::PatternNode node{};
            node.position = pCurr;
            node.direction = tang;
            node.radius = std::max(0.0f, path.samples[i].halfWidth * params.radiusScale);
            node.arcLengthFromRoot = runningArc;
            node.normalizedArcLength = std::clamp(runningArc * invTotalArc, 0.0f, 1.0f);
            node.parentNode = (i == 0u) ? math2B::PatternNode::kNoNode : (baseNode + static_cast<std::uint32_t>(i - 1u));
            node.strahlerOrder = 1u;
            node.phaseGroup = static_cast<std::uint8_t>(pathIdx & 3u);
            node.kind = (i == 0u)
                ? math2B::PatternNodeKind::Root
                : ((!path.closed && i + 1u == n) ? math2B::PatternNodeKind::Tip
                                                 : math2B::PatternNodeKind::BranchInternal);
            (void)graph.addNode(node);
        }

        const auto netId = static_cast<std::uint16_t>(std::min<std::size_t>(pathIdx, 65'535u));
        for (std::size_t i = 0u; i + 1u < n; ++i) {
            const auto from = baseNode + static_cast<std::uint32_t>(i);
            const auto to = baseNode + static_cast<std::uint32_t>(i + 1u);
            (void)graph.addEdge(from, to, params.flowIntensity, netId, false);
        }
        if (path.closed) {
            const auto last = baseNode + static_cast<std::uint32_t>(n - 1u);
            (void)graph.addEdge(last, baseNode, params.flowIntensity, netId, true);
        }
    }

    if (params.declareNetworkContract) {
        if (!graph.declareNetworkContract(
                params.graphId,
                math2B::PatternTopologyKind::CyclicNetwork,
                params.units,
                params.attachment)) {
            return fail(PatternGenerationFailure::InvalidInput, "failed to declare network contract on lowered path graph");
        }
    }

    if (params.buildSpatialIndex2D) {
        // Each edge can overlap many cells; a fixed per-edge allowance cannot
        // bound the CSR references. Let the builder charge its actual cell
        // ranges and scratch against the budget left after retained graph data.
        const auto indexBudget = static_cast<std::size_t>(std::min<std::uint64_t>(
            limits.maxWorkingBytes - bytes, std::numeric_limits<std::size_t>::max()));
        try {
            graph.buildSpatialIndex2D(domain.min, domain.max, params.spatialGridResolution,
                                      params.embedOnXZPlane, indexBudget);
        } catch (const std::length_error&) {
            return fail(PatternGenerationFailure::ScratchLimit, "path-to-graph spatial index exceeds storage limit");
        }
    }

    return graph;
}

} // namespace mgfx::procedural2B::patterns
