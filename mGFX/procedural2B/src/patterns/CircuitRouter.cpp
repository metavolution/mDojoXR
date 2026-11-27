#include "mgfx/procedural2B/patterns/CircuitRouter.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <vector>

namespace mgfx::procedural2B::patterns {

namespace {

[[nodiscard]] math::vec3 lift2D(const math::vec2& p, bool useXZ, float planeCoord) noexcept {
    return useXZ ? math::vec3(p.x, planeCoord, p.y) : math::vec3(p.x, p.y, planeCoord);
}

struct PolylineTrack {
    std::vector<math::vec2> pts;
    float flow = 1.0f;
    std::uint16_t netId = 0u;
    bool startVia = true;
    bool endVia = true;
};

void emitTrackWithSymmetry(math2B::PatternGraph& graph,
                           const PolylineTrack& track,
                           const CircuitRouterParams& params,
                           const math::vec2& center) {
    if (track.pts.size() < 2u) return;

    auto emitTransformed = [&](auto&& xform, std::uint16_t symGroup) {
        std::uint32_t prev = 0u;
        float runningArc = 0.0f;
        std::vector<float> cumArc(track.pts.size(), 0.0f);
        for (std::size_t i = 1; i < track.pts.size(); ++i) {
            runningArc += glm::length(track.pts[i] - track.pts[i - 1u]);
            cumArc[i] = runningArc;
        }
        const float invTotal = runningArc > 1.0e-6f ? (1.0f / runningArc) : 0.0f;

        for (std::size_t i = 0; i < track.pts.size(); ++i) {
            const math::vec2 local = track.pts[i] - center;
            const math::vec2 p = center + xform(local);

            const bool isStart = (i == 0u);
            const bool isEnd = (i + 1u == track.pts.size());
            const bool isVia = (isStart && track.startVia) || (isEnd && track.endVia);

            math2B::PatternNode nd{};
            nd.position = lift2D(p, params.embedOnXZPlane, params.planeCoord);
            nd.radius = isVia ? params.viaOuterRadius : params.traceRadius;
            nd.arcLengthFromRoot = cumArc[i];
            nd.normalizedArcLength = cumArc[i] * invTotal;
            nd.strahlerOrder = 1u;
            nd.phaseGroup = static_cast<std::uint8_t>((track.netId + symGroup) & 0x3u);
            nd.kind = isVia ? math2B::PatternNodeKind::ViaPad
                            : (isStart ? math2B::PatternNodeKind::Root
                                       : (isEnd ? math2B::PatternNodeKind::Tip
                                                : math2B::PatternNodeKind::Junction));

            const std::uint32_t cur = graph.addNode(nd);
            if (i > 0u) {
                const std::uint32_t eIdx = graph.addEdge(
                    prev, cur, track.flow,
                    static_cast<std::uint16_t>((track.netId * 8u + symGroup) & 0xFFFFu));
                if (eIdx < graph.edges.size()) {
                    graph.edges[eIdx].radiusFrom = params.traceRadius;
                    graph.edges[eIdx].radiusTo = params.traceRadius;
                }
            }
            prev = cur;
        }
    };

    // Fundamental copy:
    emitTransformed([](const math::vec2& v) noexcept { return v; }, 0u);

    if (params.symmetry == CircuitSymmetryMode::BilateralX) {
        emitTransformed([](const math::vec2& v) noexcept { return math::vec2(-v.x, v.y); }, 1u);
    } else if (params.symmetry == CircuitSymmetryMode::QuadrantD2) {
        emitTransformed([](const math::vec2& v) noexcept { return math::vec2(-v.x,  v.y); }, 1u);
        emitTransformed([](const math::vec2& v) noexcept { return math::vec2( v.x, -v.y); }, 2u);
        emitTransformed([](const math::vec2& v) noexcept { return math::vec2(-v.x, -v.y); }, 3u);
    } else if (params.symmetry == CircuitSymmetryMode::MandalaD4) {
        emitTransformed([](const math::vec2& v) noexcept { return math::vec2(-v.x,  v.y); }, 1u);
        emitTransformed([](const math::vec2& v) noexcept { return math::vec2( v.x, -v.y); }, 2u);
        emitTransformed([](const math::vec2& v) noexcept { return math::vec2(-v.x, -v.y); }, 3u);
        emitTransformed([](const math::vec2& v) noexcept { return math::vec2( v.y,  v.x); }, 4u);
        emitTransformed([](const math::vec2& v) noexcept { return math::vec2(-v.y,  v.x); }, 5u);
        emitTransformed([](const math::vec2& v) noexcept { return math::vec2( v.y, -v.x); }, 6u);
        emitTransformed([](const math::vec2& v) noexcept { return math::vec2(-v.y, -v.x); }, 7u);
    }
}

} // namespace

math2B::PatternGraph generateCircuitPattern(
    const CircuitRouterParams& params,
    const SeedTree& seed) {
    math2B::PatternGraph graph;

    const math::vec2 domMin = glm::min(params.domainMin, params.domainMax);
    const math::vec2 domMax = glm::max(params.domainMin, params.domainMax);
    const math::vec2 center = 0.5f * (domMin + domMax);
    const math::vec2 halfExt = glm::max(0.5f * (domMax - domMin), math::vec2(0.05f));
    const float activeFrac = std::clamp(params.activeFraction, 0.1f, 1.0f);
    const float pitch = std::max(0.01f, params.gridPitch);

    auto snapGrid = [&](float x) noexcept {
        return std::round(x / pitch) * pitch;
    };

    // 1. Optional central octagonal IC / holocron sanctuary ring:
    const float coreR = std::min(halfExt.x, halfExt.y) * 0.20f;
    if (params.includeCentralCoreRing && coreR > params.viaOuterRadius * 1.5f) {
        std::uint32_t octNodes[8]{};
        for (int k = 0; k < 8; ++k) {
            const float a = (std::numbers::pi_v<float> * 0.25f) * static_cast<float>(k) +
                            (std::numbers::pi_v<float> * 0.125f);
            const math::vec2 p = center + coreR * math::vec2(std::cos(a), std::sin(a));
            octNodes[k] = graph.addNode(math2B::PatternNode{
                .position = lift2D(p, params.embedOnXZPlane, params.planeCoord),
                .radius = (k % 2 == 0) ? params.viaOuterRadius * 0.85f : params.traceRadius * 1.35f,
                .arcLengthFromRoot = static_cast<float>(k) * 0.125f,
                .normalizedArcLength = static_cast<float>(k) * 0.125f,
                .strahlerOrder = 2u,
                .kind = (k % 2 == 0) ? math2B::PatternNodeKind::ViaPad : math2B::PatternNodeKind::Junction,
            });
        }
        for (int k = 0; k < 8; ++k) {
            const std::uint32_t eIdx = graph.addEdge(octNodes[k], octNodes[(k + 1) % 8], 1.15f, 0u);
            if (eIdx < graph.edges.size()) {
                graph.edges[eIdx].radiusFrom = params.traceRadius * 1.35f;
                graph.edges[eIdx].radiusTo = params.traceRadius * 1.35f;
            }
        }
    }

    // 2. Synthesize 45-degree octilinear multi-lane bus bundles:
    SeedStream busRng = seed.child("buses").stream();
    const SeedTree busRank = seed.child("bus_rank");

    const std::uint32_t bundles = std::max(1u, params.busBundleCount);
    const std::uint32_t maxLanes = std::max(1u, params.lanesPerBundle);

    for (std::uint32_t b = 0; b < bundles; ++b) {
        // Choose bundle origin & destination in the fundamental domain wedge:
        math::vec2 startLocal{};
        math::vec2 endLocal{};

        if (params.symmetry == CircuitSymmetryMode::Asymmetric) {
            startLocal = {
                snapGrid(busRng.range(-halfExt.x * 0.88f, halfExt.x * 0.88f)),
                snapGrid(busRng.range(-halfExt.y * 0.88f, halfExt.y * 0.88f)),
            };
            endLocal = {
                snapGrid(busRng.range(-halfExt.x * 0.88f, halfExt.x * 0.88f)),
                snapGrid(busRng.range(-halfExt.y * 0.88f, halfExt.y * 0.88f)),
            };
        } else if (params.symmetry == CircuitSymmetryMode::BilateralX) {
            startLocal = {
                snapGrid(busRng.range(coreR * 0.9f, halfExt.x * 0.42f)),
                snapGrid(busRng.range(-halfExt.y * 0.85f, halfExt.y * 0.85f)),
            };
            endLocal = {
                snapGrid(busRng.range(halfExt.x * 0.35f, halfExt.x * 0.90f)),
                snapGrid(busRng.range(-halfExt.y * 0.88f, halfExt.y * 0.88f)),
            };
        } else {
            // Quadrant D2 or Mandala D4 fundamental positive quadrant:
            startLocal = {
                snapGrid(busRng.range(coreR * 0.85f, halfExt.x * 0.45f)),
                snapGrid(busRng.range(pitch, halfExt.y * 0.45f)),
            };
            endLocal = {
                snapGrid(busRng.range(halfExt.x * 0.45f, halfExt.x * 0.90f)),
                snapGrid(busRng.range(halfExt.y * 0.25f, halfExt.y * 0.90f)),
            };
            if (params.symmetry == CircuitSymmetryMode::MandalaD4 && endLocal.y > endLocal.x) {
                std::swap(endLocal.x, endLocal.y);
            }
        }

        const bool horizontalFirst = busRng.chance(0.5f);
        const float bundleFlow = busRng.range(0.65f, 1.25f);
        const std::uint32_t laneCount = static_cast<std::uint32_t>(busRng.rangeInt(1, static_cast<std::int32_t>(maxLanes)));

        if (busRank.densityRank(b) > activeFrac) {
            continue;
        }

        // Compute orthogonal normal for parallel multi-lane offset:
        const math::vec2 overall = endLocal - startLocal;
        if (glm::length(overall) < pitch * 1.5f) continue;
        const math::vec2 perp = glm::normalize(math::vec2(-overall.y, overall.x));

        for (std::uint32_t lane = 0; lane < laneCount; ++lane) {
            const float laneCentered = static_cast<float>(lane) - 0.5f * static_cast<float>(laneCount - 1u);
            const math::vec2 laneOffset = perp * (laneCentered * params.laneSpacing);

            const math::vec2 p0 = center + startLocal + laneOffset;
            const math::vec2 p3 = center + endLocal + laneOffset;
            const math::vec2 delta = p3 - p0;
            const float dx = delta.x;
            const float dy = delta.y;
            const float adx = std::abs(dx);
            const float ady = std::abs(dy);
            const float diag = std::min(adx, ady);

            PolylineTrack track{};
            track.flow = bundleFlow * (1.0f - 0.08f * std::abs(laneCentered));
            track.netId = static_cast<std::uint16_t>(b + 1u);
            track.startVia = true;
            track.endVia = true;
            track.pts.push_back(p0);

            // Exact 45-degree octilinear dogleg routing (axis -> 45° diagonal -> axis):
            if (diag > params.chamferLength * 0.35f) {
                const float sx = (dx >= 0.0f) ? 1.0f : -1.0f;
                const float sy = (dy >= 0.0f) ? 1.0f : -1.0f;
                if (adx >= ady) {
                    const float straight = adx - diag;
                    if (horizontalFirst) {
                        const math::vec2 p1 = p0 + math::vec2(sx * straight * 0.55f, 0.0f);
                        const math::vec2 p2 = p1 + math::vec2(sx * diag, sy * diag);
                        if (glm::length(p1 - p0) > 1.0e-4f) track.pts.push_back(p1);
                        if (glm::length(p2 - p1) > 1.0e-4f) track.pts.push_back(p2);
                    } else {
                        const math::vec2 p1 = p0 + math::vec2(sx * diag, sy * diag);
                        if (glm::length(p1 - p0) > 1.0e-4f) track.pts.push_back(p1);
                    }
                } else {
                    const float straight = ady - diag;
                    if (!horizontalFirst) {
                        const math::vec2 p1 = p0 + math::vec2(0.0f, sy * straight * 0.55f);
                        const math::vec2 p2 = p1 + math::vec2(sx * diag, sy * diag);
                        if (glm::length(p1 - p0) > 1.0e-4f) track.pts.push_back(p1);
                        if (glm::length(p2 - p1) > 1.0e-4f) track.pts.push_back(p2);
                    } else {
                        const math::vec2 p1 = p0 + math::vec2(sx * diag, sy * diag);
                        if (glm::length(p1 - p0) > 1.0e-4f) track.pts.push_back(p1);
                    }
                }
            }
            if (glm::length(p3 - track.pts.back()) > 1.0e-4f) {
                track.pts.push_back(p3);
            }

            emitTrackWithSymmetry(graph, track, params, center);
        }
    }

    if (params.strictGraphContract && !graph.declareNetworkContract(
        seed.child("circuit-graph-v1").key(), math2B::PatternTopologyKind::CyclicNetwork, params.graphUnits))
        throw std::invalid_argument("circuit graph contract rejected");
    graph.buildSpatialIndex2D(domMin, domMax, 56u, params.embedOnXZPlane);
    return graph;
}

} // namespace mgfx::procedural2B::patterns
