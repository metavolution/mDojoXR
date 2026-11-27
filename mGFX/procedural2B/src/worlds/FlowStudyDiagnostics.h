#pragma once

// Private diagnostics for the fixed, open-path FlowRealizations recipe.
// These do not change geometry or claim texture/pixel equivalence.
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <vector>

#include "mgfx/procedural2B/math/ParallelTransportSpline.h"
#include "mgfx/procedural2B/math/PatternGraph.h"
#include "mgfx/procedural2B/math/SampledPath2D.h"
#include "mgfx/scene/Scene.h"

namespace mgfx::procedural2B::worlds::flow_study_diagnostics {

struct Alignment {
    double sourceToTubeObserved = 0.0;
    double tubeToSourceObserved = 0.0;
    double upperBound = 0.0;
    double endpointError = 0.0;
    double ringReconstructionError = 0.0;
    double capExtension = 0.0;
};

inline double distanceToSegment(const glm::dvec3& p, const glm::dvec3& a, const glm::dvec3& b) {
    const auto delta = b - a;
    const double length2 = glm::dot(delta, delta);
    const double t = length2 > 0.0 ? std::clamp(glm::dot(p - a, delta) / length2, 0.0, 1.0) : 0.0;
    return glm::length(p - (a + t * delta));
}

inline double distanceToPolyline(const glm::dvec3& p, const std::vector<glm::dvec3>& line) {
    double result = std::numeric_limits<double>::infinity();
    for (std::size_t i = 1; i < line.size(); ++i)
        result = std::min(result, distanceToSegment(p, line[i - 1], line[i]));
    return result;
}

// Verify every source node/edge and chain, including widths and ordering, so
// provenance counts cannot conceal an omitted or reassigned segment.
inline void verifyGraph(const std::vector<math2B::SampledPath2D>& paths,
                        const math2B::PatternGraph& graph) {
    if (paths.empty()) throw std::invalid_argument("flow motif contains no paths");
    std::size_t node = 0, edge = 0;
    for (const auto& path : paths) {
        if (path.closed || path.samples.size() < 2) throw std::invalid_argument("flow path is not open");
        for (std::size_t i = 0; i < path.samples.size(); ++i, ++node) {
            if (node >= graph.nodes.size()) throw std::invalid_argument("flow graph omitted node");
            const auto& sample = path.samples[i];
            const auto& n = graph.nodes[node];
            if (!std::isfinite(sample.position.x) || !std::isfinite(sample.position.y) ||
                !std::isfinite(sample.halfWidth) || sample.halfWidth <= 0.0f ||
                n.position != math::vec3(sample.position, 0.0f) || n.radius != sample.halfWidth ||
                n.parentNode != (i ? static_cast<std::uint32_t>(node - 1) : math2B::PatternNode::kNoNode))
                throw std::invalid_argument("flow graph node differs from source");
            if (i) {
                if (edge >= graph.edges.size()) throw std::invalid_argument("flow graph omitted edge");
                const auto& e = graph.edges[edge++];
                if (e.from != node - 1 || e.to != node || e.isAnastomosisBridge ||
                    e.radiusFrom != path.samples[i - 1].halfWidth || e.radiusTo != sample.halfWidth)
                    throw std::invalid_argument("flow graph edge differs from source");
            }
        }
    }
    if (node != graph.nodes.size() || edge != graph.edges.size())
        throw std::invalid_argument("flow graph contains extra topology");
}

// The current fixed study sweeps independent open chains with two samples per
// source segment, eight radial vertices plus a seam, and two cap vertices.
// Recover ring centres from the actual mesh, and check them against the same
// spline frames the sweeper uses. For each source segment the corresponding
// emitted centreline has two chords. Match its middle ring to the closest
// point on the source segment, then linearly match each half to that point.
// The pairwise difference is piecewise linear, so its maximum occurs at an
// endpoint or the middle ring. Projection avoids mistaking different speeds
// along the same straight line for a geometric alignment error.
// That is a continuous, bidirectional Hausdorff upper bound. Distances sampled
// at both polylines' vertices and midpoints are lower bounds; their gap to the
// upper bound is the stated sampling uncertainty, not a measurement of pixels.
inline Alignment measureTube(const std::vector<math2B::SampledPath2D>& paths,
                             const math2B::PatternGraph& graph, const scene::MeshData& mesh,
                             math2B::SplineCenterlineMode mode = math2B::SplineCenterlineMode::CatmullRom) {
    verifyGraph(paths, graph);
    const auto chains = graph.extractSweptChains();
    if (chains.size() != paths.size()) throw std::invalid_argument("flow sweep chain count mismatch");
    Alignment out{};
    std::size_t nodeBase = 0, vertexBase = 0, indexBase = 0;
    for (std::size_t p = 0; p < paths.size(); ++p) {
        const auto& path = paths[p];
        const auto& chain = chains[p];
        if (chain.size() != path.samples.size()) throw std::invalid_argument("flow sweep omitted path nodes");
        std::vector<math2B::ParallelTransportSpline::ControlPoint> points;
        std::vector<glm::dvec3> source;
        for (std::size_t i = 0; i < chain.size(); ++i) {
            if (chain[i] != nodeBase + i) throw std::invalid_argument("flow sweep changed path ordering");
            const auto& n = graph.nodes[chain[i]];
            points.push_back({n.position, n.radius});
            source.emplace_back(n.position);
        }
        nodeBase += chain.size();
        const math2B::ParallelTransportSpline spline(std::move(points), 2u, {0, 0, 1}, 0.0f, 4096u, mode);
        const auto& frames = spline.samples();
        if (frames.size() != 2u * (source.size() - 1u) + 1u)
            throw std::invalid_argument("flow spline omitted rings");
        const auto needed = frames.size() * 9u + 2u;
        if (vertexBase > mesh.vertices.size() || needed > mesh.vertices.size() - vertexBase)
            throw std::invalid_argument("flow tube mesh omitted rings or caps");
        const auto expectIndex = [&](std::size_t expected) {
            if (indexBase >= mesh.indices.size() || mesh.indices[indexBase++] != expected)
                throw std::invalid_argument("flow tube strip or cap connectivity differs");
        };
        // Verify the actual index stream, not merely its length: each pair of
        // neighboring rings has eight connected quads, followed by two fans.
        for (std::size_t r = 0; r + 1u < frames.size(); ++r) {
            for (std::size_t j = 0; j < 8u; ++j) {
                const auto a = vertexBase + r * 9u + j;
                const auto b = a + 9u;
                expectIndex(a); expectIndex(a + 1u); expectIndex(b + 1u);
                expectIndex(a); expectIndex(b + 1u); expectIndex(b);
            }
        }
        const auto startCapIndex = vertexBase + frames.size() * 9u;
        const auto endCapIndex = startCapIndex + 1u;
        const auto lastRing = vertexBase + (frames.size() - 1u) * 9u;
        for (std::size_t j = 0; j < 8u; ++j) {
            expectIndex(startCapIndex); expectIndex(vertexBase + j + 1u); expectIndex(vertexBase + j);
        }
        for (std::size_t j = 0; j < 8u; ++j) {
            expectIndex(endCapIndex); expectIndex(lastRing + j); expectIndex(lastRing + j + 1u);
        }
        std::vector<glm::dvec3> centers;
        centers.reserve(frames.size());
        for (std::size_t r = 0; r < frames.size(); ++r) {
            glm::dvec3 center(0.0);
            for (std::size_t j = 0; j < 8u; ++j) center += glm::dvec3(mesh.vertices[vertexBase + r * 9u + j].position);
            center /= 8.0;
            const double error = glm::length(center - glm::dvec3(frames[r].position));
            if (!std::isfinite(error) || error > 0.00001)
                throw std::invalid_argument("flow tube ring differs from expected spline");
            out.ringReconstructionError = std::max(out.ringReconstructionError, error);
            centers.push_back(center);
        }
        const auto startCap = glm::dvec3(mesh.vertices[vertexBase + frames.size() * 9u].position);
        const auto endCap = glm::dvec3(mesh.vertices[vertexBase + frames.size() * 9u + 1u].position);
        const double startCapError = glm::length(startCap - centers.front());
        const double endCapDistance = glm::length(endCap - centers.back());
        const double expectedExtension = 0.45 * std::max(0.001, static_cast<double>(frames.back().radius));
        const auto expectedEndCap = glm::dvec3(frames.back().position) +
                                    glm::dvec3(frames.back().tangent) * expectedExtension;
        if (!std::isfinite(startCapError) || !std::isfinite(endCapDistance) || startCapError > 0.00001 ||
            glm::length(endCap - expectedEndCap) > 0.00001)
            throw std::invalid_argument("flow tube cap missing or misplaced");
        out.capExtension = std::max(out.capExtension, endCapDistance);
        out.endpointError = std::max({out.endpointError, glm::length(source.front() - centers.front()),
                                      glm::length(source.back() - centers.back())});
        for (std::size_t i = 0; i + 1u < source.size(); ++i) {
            const auto midpoint = (source[i] + source[i + 1u]) * 0.5;
            out.upperBound = std::max({out.upperBound, glm::length(source[i] - centers[2u * i]),
                distanceToSegment(centers[2u * i + 1u], source[i], source[i + 1u]),
                glm::length(source[i + 1u] - centers[2u * i + 2u])});
            out.sourceToTubeObserved = std::max({out.sourceToTubeObserved,
                distanceToPolyline(source[i], centers), distanceToPolyline(midpoint, centers),
                distanceToPolyline(source[i + 1u], centers)});
        }
        for (std::size_t i = 0; i + 1u < centers.size(); ++i)
            out.tubeToSourceObserved = std::max({out.tubeToSourceObserved,
                distanceToPolyline(centers[i], source), distanceToPolyline((centers[i] + centers[i + 1u]) * 0.5, source),
                distanceToPolyline(centers[i + 1u], source)});
        vertexBase += needed;
    }
    if (vertexBase != mesh.vertices.size() || indexBase != mesh.indices.size())
        throw std::invalid_argument("flow tube mesh has missing or extra topology");
    return out;
}

} // namespace mgfx::procedural2B::worlds::flow_study_diagnostics
