#include "mgfx/procedural2B/patterns/MyceliumNetwork.h"

#include <stdexcept>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

#include "mgfx/procedural2B/math/ScalarField2D.h"

namespace mgfx::procedural2B::patterns {

namespace {

[[nodiscard]] math::vec3 lift2D(const math::vec2& p, bool useXZ, float planeCoord) noexcept {
    return useXZ ? math::vec3(p.x, planeCoord, p.y) : math::vec3(p.x, p.y, planeCoord);
}

[[nodiscard]] math::vec2 proj2D(const math::vec3& p, bool useXZ) noexcept {
    return useXZ ? math::vec2(p.x, p.z) : math::vec2(p.x, p.y);
}

[[nodiscard]] math::vec2 rotate2D(const math::vec2& v, float angleRad) noexcept {
    const float c = std::cos(angleRad);
    const float s = std::sin(angleRad);
    return {v.x * c - v.y * s, v.x * s + v.y * c};
}

} // namespace

math2B::PatternGraph generateMyceliumNetwork(
    const MyceliumNetworkParams& params,
    const SeedTree& seed) {
    math2B::PatternGraph graph;

    const math::vec2 domMin = glm::min(params.domainMin, params.domainMax);
    const math::vec2 domMax = glm::max(params.domainMin, params.domainMax);
    const math::vec2 domSpan = glm::max(domMax - domMin, math::vec2(1.0e-3f));
    const float activeFrac = std::clamp(params.activeFraction, 0.1f, 1.0f);

    // 1. Generate nutrient chemotaxis hotspots:
    struct Nutrient {
        math::vec2 pos{0.0f};
        float strength = 1.0f;
    };
    std::vector<Nutrient> nutrients;
    {
        SeedStream nutRng = seed.child("nutrients").stream();
        const SeedTree nutRank = seed.child("nutrient_rank");
        for (std::uint32_t i = 0; i < params.nutrientHotspotCount; ++i) {
            const math::vec2 p{
                domMin.x + domSpan.x * nutRng.range(0.08f, 0.92f),
                domMin.y + domSpan.y * nutRng.range(0.08f, 0.92f),
            };
            const float strength = nutRng.range(0.6f, 1.4f);
            if (nutRank.densityRank(i) <= activeFrac) {
                nutrients.push_back({p, strength});
            }
        }
    }

    // 2. Spawn inoculum spore roots and initial radially-arranged hyphal tips:
    struct ActiveTip {
        std::uint32_t nodeIdx = 0u;
        math::vec2 pos{0.0f};
        math::vec2 dir{1.0f, 0.0f};
        std::uint32_t generationDepth = 0u;
        std::uint16_t colonyId = 0u;
        float energy = 1.0f;
        bool alive = true;
    };
    std::vector<ActiveTip> tips;
    std::vector<std::uint32_t> nodeDepth;
    nodeDepth.reserve(params.maxNodes);

    {
        SeedStream sporeRng = seed.child("spores").stream();
        const std::uint32_t sporeCount = std::max(1u, params.sporeRootCount);
        const std::uint32_t tipsPerSpore = std::max(2u, params.initialTipsPerSpore);

        for (std::uint32_t s = 0; s < sporeCount && graph.nodes.size() < params.maxNodes; ++s) {
            const math::vec2 sporePos{
                domMin.x + domSpan.x * sporeRng.range(0.18f, 0.82f),
                domMin.y + domSpan.y * sporeRng.range(0.18f, 0.82f),
            };
            const std::uint32_t rootNode = graph.addNode(math2B::PatternNode{
                .position = lift2D(sporePos, params.embedOnXZPlane, params.planeCoord),
                .radius = params.tipRadius,
                .kind = math2B::PatternNodeKind::Root,
            });
            nodeDepth.push_back(0u);

            const float baseAngle = sporeRng.range(0.0f, 2.0f * std::numbers::pi_v<float>);
            for (std::uint32_t k = 0; k < tipsPerSpore; ++k) {
                const float angle = baseAngle +
                                    (2.0f * std::numbers::pi_v<float> * static_cast<float>(k)) /
                                        static_cast<float>(tipsPerSpore) +
                                    sporeRng.range(-0.18f, 0.18f);
                tips.push_back(ActiveTip{
                    .nodeIdx = rootNode,
                    .pos = sporePos,
                    .dir = {std::cos(angle), std::sin(angle)},
                    .generationDepth = 0u,
                    .colonyId = static_cast<std::uint16_t>(s),
                    .energy = 1.0f,
                    .alive = true,
                });
            }
        }
    }

    const float stepLen = std::max(1.0e-3f, params.stepLength);
    const float fuseRadius = std::max(stepLen * 0.85f, params.anastomosisRadius);
    const float fuseRadiusSq = fuseRadius * fuseRadius;
    const auto curlSeed = static_cast<std::uint32_t>(seed.child("curl").key() & 0xFFFFFFFFu);
    SeedStream growthRng = seed.child("growth").stream();

    // 3. Step hyphal tips with curl meandering, nutrient chemotaxis, branching & anastomosis:
    for (std::uint32_t step = 0; step < params.maxSteps; ++step) {
        if (graph.nodes.size() >= params.maxNodes || tips.empty()) break;

        std::vector<ActiveTip> nextTips;
        nextTips.reserve(tips.size() * 2u);

        for (auto& tip : tips) {
            if (!tip.alive || graph.nodes.size() >= params.maxNodes) continue;

            // Chemotactic gradient toward nearby nutrients:
            math::vec2 chemo{0.0f};
            for (const auto& nut : nutrients) {
                const math::vec2 d = nut.pos - tip.pos;
                const float distSq = glm::dot(d, d) + 0.02f;
                chemo += (d / std::sqrt(distSq)) * (nut.strength / distSq);
            }
            if (glm::length(chemo) > 1.0e-5f) {
                chemo = glm::normalize(chemo);
            }

            // Divergence-free curl meander:
            math::vec2 curl = math2B::curlNoise2D(tip.pos * params.curlFrequency, 3u, curlSeed);
            if (glm::length(curl) > 1.0e-5f) {
                curl = glm::normalize(curl);
            }

            math::vec2 steer = tip.dir +
                               chemo * params.chemotaxisWeight +
                               curl * params.curlMeanderWeight;
            const float steerLen = glm::length(steer);
            steer = (steerLen > 1.0e-5f) ? (steer / steerLen) : tip.dir;

            const math::vec2 candidatePos = tip.pos + steer * stepLen;

            // Domain boundary soft reflection / termination:
            if (candidatePos.x < domMin.x || candidatePos.x > domMax.x ||
                candidatePos.y < domMin.y || candidatePos.y > domMax.y) {
                continue;
            }

            // Check anastomosis (loop fusion) with existing non-nearby hyphal nodes:
            std::uint32_t fuseTarget = std::numeric_limits<std::uint32_t>::max();
            float bestFuseDistSq = fuseRadiusSq;
            for (std::uint32_t n = 0; n < static_cast<std::uint32_t>(graph.nodes.size()); ++n) {
                if (n == tip.nodeIdx) continue;
                const std::uint32_t depthDiff =
                    (tip.generationDepth > nodeDepth[n])
                        ? (tip.generationDepth - nodeDepth[n])
                        : (nodeDepth[n] - tip.generationDepth);
                // Allow inter-colony fusion at any depth or intra-colony loop fusion once separated:
                if (depthDiff < params.minTopologicalSeparationForFusion && n + 4u >= tip.nodeIdx) {
                    continue;
                }
                const math::vec2 existing2D = proj2D(graph.nodes[n].position, params.embedOnXZPlane);
                const math::vec2 diff = existing2D - candidatePos;
                const float dSq = glm::dot(diff, diff);
                if (dSq < bestFuseDistSq) {
                    bestFuseDistSq = dSq;
                    fuseTarget = n;
                }
            }

            if (fuseTarget != std::numeric_limits<std::uint32_t>::max()) {
                // Fuse tip into existing node to create an anastomosis transport bridge!
                graph.nodes[fuseTarget].kind = math2B::PatternNodeKind::AnastomosisLoop;
                (void)graph.addEdge(tip.nodeIdx, fuseTarget,
                                    std::clamp(tip.energy * 1.15f, 0.25f, 1.5f),
                                    tip.colonyId,
                                    /*isAnastomosisBridge=*/true);
                continue;
            }

            // Advance normal hyphal node:
            const std::uint32_t newNode = graph.addNode(math2B::PatternNode{
                .position = lift2D(candidatePos, params.embedOnXZPlane, params.planeCoord),
                .direction = lift2D(steer, params.embedOnXZPlane, 0.0f),
                .radius = params.tipRadius,
                .kind = math2B::PatternNodeKind::Tip,
            });
            nodeDepth.push_back(tip.generationDepth + 1u);
            (void)graph.addEdge(tip.nodeIdx, newNode,
                                std::clamp(tip.energy, 0.2f, 1.2f),
                                tip.colonyId,
                                /*isAnastomosisBridge=*/false);

            // Dichotomous branching modulated by activeFraction:
            const float effectiveBranchProb = params.branchProbability * (0.5f + 0.5f * activeFrac);
            if (growthRng.chance(effectiveBranchProb) &&
                graph.nodes.size() + 2u < params.maxNodes) {
                const float angle = params.branchHalfAngleRadians * growthRng.range(0.75f, 1.25f);
                nextTips.push_back(ActiveTip{
                    .nodeIdx = newNode,
                    .pos = candidatePos,
                    .dir = rotate2D(steer, angle),
                    .generationDepth = tip.generationDepth + 1u,
                    .colonyId = tip.colonyId,
                    .energy = tip.energy * 0.94f,
                    .alive = true,
                });
                nextTips.push_back(ActiveTip{
                    .nodeIdx = newNode,
                    .pos = candidatePos,
                    .dir = rotate2D(steer, -angle),
                    .generationDepth = tip.generationDepth + 1u,
                    .colonyId = tip.colonyId,
                    .energy = tip.energy * 0.94f,
                    .alive = true,
                });
            } else {
                nextTips.push_back(ActiveTip{
                    .nodeIdx = newNode,
                    .pos = candidatePos,
                    .dir = steer,
                    .generationDepth = tip.generationDepth + 1u,
                    .colonyId = tip.colonyId,
                    .energy = tip.energy * 0.985f,
                    .alive = true,
                });
            }
        }

        tips = std::move(nextTips);
    }

    if (params.strictForestTopology) {
        const auto result = graph.solveForestTopologyAndMurrayRadii(
            math2B::PatternTopologyKind::ForestWithBridges,
            params.tipRadius, params.murrayExponent, params.maxRootRadius);
        if (!result.valid()) throw std::invalid_argument("mycelium forest topology rejected");
        if (!graph.declareForestContract(seed.child("mycelium-graph-v1").key(),
                math2B::PatternTopologyKind::ForestWithBridges, params.graphUnits))
            throw std::invalid_argument("mycelium graph contract rejected");
    } else {
        graph.solveTopologyAndMurrayRadii(params.tipRadius, params.murrayExponent, params.maxRootRadius);
    }
    graph.buildSpatialIndex2D(domMin, domMax, 48u, params.embedOnXZPlane);
    return graph;
}

} // namespace mgfx::procedural2B::patterns
