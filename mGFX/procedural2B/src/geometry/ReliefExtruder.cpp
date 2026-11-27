#include "mgfx/procedural2B/geometry/ReliefExtruder.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <vector>

#include "mgfx/procedural2B/math/ScalarField2D.h"

namespace mgfx::procedural2B::geometry {

namespace {

void reserveGrid(scene::MeshData& mesh, std::uint32_t u, std::uint32_t v) {
    const auto maxCount = static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max());
    // Each extra row/column and all triangle indices must fit the mesh ABI.
    // Widen before adding/multiplying to avoid wrapping the loop bounds.
    if (u == maxCount || v == maxCount)
        throw std::length_error("relief grid dimensions exceed mesh limits");
    const auto cells = static_cast<std::uint64_t>(u) * v;
    const auto vertices = (static_cast<std::uint64_t>(u) + 1u) *
                          (static_cast<std::uint64_t>(v) + 1u);
    if (cells > maxCount / 6u || vertices > maxCount ||
        vertices > mesh.vertices.max_size() || cells * 6u > mesh.indices.max_size())
        throw std::length_error("relief grid exceeds mesh allocation limits");
    mesh.vertices.reserve(static_cast<std::size_t>(vertices));
    mesh.indices.reserve(static_cast<std::size_t>(cells * 6u));
}

void appendQuad(scene::MeshData& mesh,
                const math::vec3& p0,
                const math::vec3& p1,
                const math::vec3& p2,
                const math::vec3& p3,
                const math::vec3& normal,
                const math::vec2& uv0,
                const math::vec2& uv1,
                const math::vec2& uv2,
                const math::vec2& uv3,
                const math::vec4& color) {
    const auto base = static_cast<std::uint32_t>(mesh.vertices.size());
    math::vec3 tang = p1 - p0;
    const float tLen = glm::length(tang);
    tang = (tLen > 1.0e-6f) ? (tang / tLen) : math::vec3(1.0f, 0.0f, 0.0f);
    const math::vec4 t4{tang.x, tang.y, tang.z, 1.0f};

    mesh.vertices.push_back({p0, normal, uv0, color, t4});
    mesh.vertices.push_back({p1, normal, uv1, color, t4});
    mesh.vertices.push_back({p2, normal, uv2, color, t4});
    mesh.vertices.push_back({p3, normal, uv3, color, t4});

    mesh.indices.push_back(base + 0u);
    mesh.indices.push_back(base + 1u);
    mesh.indices.push_back(base + 2u);
    mesh.indices.push_back(base + 0u);
    mesh.indices.push_back(base + 2u);
    mesh.indices.push_back(base + 3u);
}

} // namespace

scene::MeshData buildArchitecturalBox(
    const std::string& name,
    const math::vec3& halfExtents,
    const math::vec3& center,
    float uvPerMeter,
    const math::vec4& vertexColor) {
    scene::MeshData mesh{};
    mesh.name = name;
    mesh.vertices.reserve(24u);
    mesh.indices.reserve(36u);

    const math::vec3 h = glm::max(halfExtents, math::vec3(1.0e-4f));
    const float sx = 2.0f * h.x * uvPerMeter;
    const float sy = 2.0f * h.y * uvPerMeter;
    const float sz = 2.0f * h.z * uvPerMeter;

    // +Z front
    appendQuad(mesh,
               center + math::vec3(-h.x, -h.y,  h.z),
               center + math::vec3( h.x, -h.y,  h.z),
               center + math::vec3( h.x,  h.y,  h.z),
               center + math::vec3(-h.x,  h.y,  h.z),
               {0, 0, 1}, {0, 0}, {sx, 0}, {sx, sy}, {0, sy}, vertexColor);
    // -Z back
    appendQuad(mesh,
               center + math::vec3( h.x, -h.y, -h.z),
               center + math::vec3(-h.x, -h.y, -h.z),
               center + math::vec3(-h.x,  h.y, -h.z),
               center + math::vec3( h.x,  h.y, -h.z),
               {0, 0, -1}, {0, 0}, {sx, 0}, {sx, sy}, {0, sy}, vertexColor);
    // +X right
    appendQuad(mesh,
               center + math::vec3( h.x, -h.y,  h.z),
               center + math::vec3( h.x, -h.y, -h.z),
               center + math::vec3( h.x,  h.y, -h.z),
               center + math::vec3( h.x,  h.y,  h.z),
               {1, 0, 0}, {0, 0}, {sz, 0}, {sz, sy}, {0, sy}, vertexColor);
    // -X left
    appendQuad(mesh,
               center + math::vec3(-h.x, -h.y, -h.z),
               center + math::vec3(-h.x, -h.y,  h.z),
               center + math::vec3(-h.x,  h.y,  h.z),
               center + math::vec3(-h.x,  h.y, -h.z),
               {-1, 0, 0}, {0, 0}, {sz, 0}, {sz, sy}, {0, sy}, vertexColor);
    // +Y top
    appendQuad(mesh,
               center + math::vec3(-h.x,  h.y,  h.z),
               center + math::vec3( h.x,  h.y,  h.z),
               center + math::vec3( h.x,  h.y, -h.z),
               center + math::vec3(-h.x,  h.y, -h.z),
               {0, 1, 0}, {0, 0}, {sx, 0}, {sx, sz}, {0, sz}, vertexColor);
    // -Y bottom
    appendQuad(mesh,
               center + math::vec3(-h.x, -h.y, -h.z),
               center + math::vec3( h.x, -h.y, -h.z),
               center + math::vec3( h.x, -h.y,  h.z),
               center + math::vec3(-h.x, -h.y,  h.z),
               {0, -1, 0}, {0, 0}, {sx, 0}, {sx, sz}, {0, sz}, vertexColor);

    return mesh;
}

scene::MeshData buildSubdividedPanel(
    const std::string& name,
    const math::vec3& center,
    const math::vec3& axisU,
    const math::vec3& axisV,
    std::uint32_t subdivU,
    std::uint32_t subdivV,
    math::vec2 uvScale,
    const math::vec4& vertexColor) {
    scene::MeshData mesh{};
    mesh.name = name;

    const std::uint32_t nu = std::max(1u, subdivU);
    const std::uint32_t nv = std::max(1u, subdivV);
    const math::vec3 normal = glm::normalize(glm::cross(axisU, axisV));
    const math::vec3 tang = glm::length(axisU) > 1.0e-6f
        ? glm::normalize(axisU)
        : math::vec3(1.0f, 0.0f, 0.0f);
    const math::vec4 t4{tang.x, tang.y, tang.z, 1.0f};

    reserveGrid(mesh, nu, nv);

    for (std::uint32_t j = 0; j <= nv; ++j) {
        const float fv = static_cast<float>(j) / static_cast<float>(nv);
        const float sv = fv * 2.0f - 1.0f;
        for (std::uint32_t i = 0; i <= nu; ++i) {
            const float fu = static_cast<float>(i) / static_cast<float>(nu);
            const float su = fu * 2.0f - 1.0f;
            mesh.vertices.push_back(scene::Vertex{
                .position = center + axisU * su + axisV * sv,
                .normal = normal,
                .uv = {fu * uvScale.x, fv * uvScale.y},
                .color = vertexColor,
                .tangent = t4,
            });
        }
    }

    const std::uint32_t stride = nu + 1u;
    for (std::uint32_t j = 0; j < nv; ++j) {
        for (std::uint32_t i = 0; i < nu; ++i) {
            const std::uint32_t i00 = j * stride + i;
            const std::uint32_t i10 = i00 + 1u;
            const std::uint32_t i01 = (j + 1u) * stride + i;
            const std::uint32_t i11 = i01 + 1u;

            mesh.indices.push_back(i00);
            mesh.indices.push_back(i10);
            mesh.indices.push_back(i11);

            mesh.indices.push_back(i00);
            mesh.indices.push_back(i11);
            mesh.indices.push_back(i01);
        }
    }

    return mesh;
}

scene::MeshData extrudePatternGraphRelief(
    const math2B::PatternGraph& graph,
    const GraphExtrudeParams& params) {
    scene::MeshData mesh{};
    mesh.name = params.name;
    if (graph.nodes.empty()) return mesh;

    const math::vec3 extN = glm::length(params.extrusionNormal) > 1.0e-5f
        ? glm::normalize(params.extrusionNormal)
        : math::vec3(0.0f, 0.0f, 1.0f);
    const float depth = std::max(1.0e-4f, params.extrusionDepth);
    const float bevel = std::clamp(params.topBevelShrink, 0.25f, 1.0f);

    std::size_t padCount = 0u;
    if (params.includeViaPads) {
        for (const auto& nd : graph.nodes) {
            if (nd.kind == math2B::PatternNodeKind::ViaPad ||
                nd.kind == math2B::PatternNodeKind::OrganAnchor) {
                ++padCount;
            }
        }
    }

    const auto maxIndexCount = static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max());
    const std::uint64_t maxEdgeCapQuads = params.capOpenTerminals ? 5ull : 3ull;
    const std::uint64_t estVerts =
        static_cast<std::uint64_t>(graph.edges.size()) * (maxEdgeCapQuads * 4ull) +
        static_cast<std::uint64_t>(padCount) * 41ull;
    const std::uint64_t estIndices =
        static_cast<std::uint64_t>(graph.edges.size()) * (maxEdgeCapQuads * 6ull) +
        static_cast<std::uint64_t>(padCount) * 72ull;
    if (estVerts > maxIndexCount || estVerts > mesh.vertices.max_size() ||
        estIndices > mesh.indices.max_size()) {
        throw std::length_error("extruded pattern graph relief exceeds mesh allocation limits");
    }
    mesh.vertices.reserve(static_cast<std::size_t>(estVerts));
    mesh.indices.reserve(static_cast<std::size_t>(estIndices));

    auto safeFaceNormal = [&](const math::vec3& edgeA,
                              const math::vec3& edgeB,
                              const math::vec3& fallback) noexcept -> math::vec3 {
        const math::vec3 c = glm::cross(edgeA, edgeB);
        const float len = glm::length(c);
        return (len > 1.0e-8f) ? (c / len) : fallback;
    };

    if (params.joinMode == ReliefJoinMode::LegacyDisconnectedPrisms && !params.capOpenTerminals) {
        // 1a. Legacy disconnected per-edge chamfered prism bars (bit-identical for Room03B / Room03B2):
        for (const auto& e : graph.edges) {
            if (e.from >= graph.nodes.size() || e.to >= graph.nodes.size()) continue;
            const auto& nA = graph.nodes[e.from];
            const auto& nB = graph.nodes[e.to];

            const math::vec3 seg = nB.position - nA.position;
            const float segLen = glm::length(seg);
            if (segLen <= 1.0e-5f) continue;

            const math::vec3 dir = seg / segLen;
            math::vec3 side = glm::cross(extN, dir);
            const float sideLen = glm::length(side);
            if (sideLen <= 1.0e-5f) continue;
            side /= sideLen;

            const float wA0 = std::max(0.001f, e.radiusFrom * params.widthMultiplier);
            const float wB0 = std::max(0.001f, e.radiusTo * params.widthMultiplier);
            const float wA1 = wA0 * bevel;
            const float wB1 = wB0 * bevel;

            const math::vec3 aBaseL = nA.position + side * wA0;
            const math::vec3 aBaseR = nA.position - side * wA0;
            const math::vec3 bBaseL = nB.position + side * wB0;
            const math::vec3 bBaseR = nB.position - side * wB0;

            const math::vec3 aTopL = nA.position + side * wA1 + extN * depth;
            const math::vec3 aTopR = nA.position - side * wA1 + extN * depth;
            const math::vec3 bTopL = nB.position + side * wB1 + extN * depth;
            const math::vec3 bTopR = nB.position - side * wB1 + extN * depth;

            const float v0 = params.stampNormalizedArcLengthInUvY ? nA.normalizedArcLength : 0.0f;
            const float v1 = params.stampNormalizedArcLengthInUvY ? nB.normalizedArcLength : segLen;

            // Top cap:
            appendQuad(mesh, aTopR, bTopR, bTopL, aTopL, extN,
                       {0.25f, v0}, {0.25f, v1}, {0.75f, v1}, {0.75f, v0}, params.vertexColor);

            // Left chamfered flank:
            const math::vec3 nLeft = glm::normalize(glm::cross(bBaseL - aBaseL, aTopL - aBaseL));
            appendQuad(mesh, aBaseL, aTopL, bTopL, bBaseL, nLeft,
                       {1.0f, v0}, {0.75f, v0}, {0.75f, v1}, {1.0f, v1}, params.vertexColor);

            // Right chamfered flank:
            const math::vec3 nRight = glm::normalize(glm::cross(aTopR - aBaseR, bBaseR - aBaseR));
            appendQuad(mesh, aBaseR, bBaseR, bTopR, aTopR, nRight,
                       {0.0f, v0}, {0.0f, v1}, {0.25f, v1}, {0.25f, v0}, params.vertexColor);
        }
    } else {
        // 1b. Welded Chamfered-Miter polyline / closed-loop extrusion + optional terminal end-caps:
        struct ValidEdge {
            std::uint32_t from = 0u;
            std::uint32_t to = 0u;
            std::uint16_t netId = 0u;
            float segLen = 0.0f;
            float wFrom = 0.001f;
            float wTo = 0.001f;
            math::vec3 dir{1.0f, 0.0f, 0.0f};
            math::vec3 side{0.0f, 1.0f, 0.0f};
        };

        std::vector<ValidEdge> validEdges;
        validEdges.reserve(graph.edges.size());
        const std::size_t nodeCount = graph.nodes.size();
        std::vector<std::uint32_t> degree(nodeCount, 0u);

        for (const auto& e : graph.edges) {
            if (e.from >= nodeCount || e.to >= nodeCount || e.from == e.to) continue;
            const math::vec3 seg = graph.nodes[e.to].position - graph.nodes[e.from].position;
            const float segLen = glm::length(seg);
            if (segLen <= 1.0e-5f) continue;
            const math::vec3 dir = seg / segLen;
            math::vec3 side = glm::cross(extN, dir);
            const float sideLen = glm::length(side);
            if (sideLen <= 1.0e-5f) continue;
            side /= sideLen;

            validEdges.push_back(ValidEdge{
                .from = e.from,
                .to = e.to,
                .netId = e.netId,
                .segLen = segLen,
                .wFrom = std::max(0.001f, e.radiusFrom * params.widthMultiplier),
                .wTo = std::max(0.001f, e.radiusTo * params.widthMultiplier),
                .dir = dir,
                .side = side,
            });
            ++degree[e.from];
            ++degree[e.to];
        }

        // CSR undirected incidence table over validEdges:
        std::vector<std::uint32_t> incOffsets(nodeCount + 1u, 0u);
        for (std::size_t u = 0u; u < nodeCount; ++u) {
            incOffsets[u + 1u] = incOffsets[u] + degree[u];
        }
        std::vector<std::uint32_t> incCursor = incOffsets;
        std::vector<std::uint32_t> incEdges(incOffsets[nodeCount], 0u);
        for (std::uint32_t ei = 0u; ei < static_cast<std::uint32_t>(validEdges.size()); ++ei) {
            const auto& ve = validEdges[ei];
            incEdges[incCursor[ve.from]++] = ei;
            incEdges[incCursor[ve.to]++] = ei;
        }

        const bool weldDegree2 = (params.joinMode == ReliefJoinMode::ChamferedMiter);
        auto isWeldableJoint = [&](std::uint32_t u) noexcept -> bool {
            if (!weldDegree2 || degree[u] != 2u) return false;
            const std::uint32_t e0 = incEdges[incOffsets[u]];
            const std::uint32_t e1 = incEdges[incOffsets[u] + 1u];
            return validEdges[e0].netId == validEdges[e1].netId;
        };

        struct OrientedSeg {
            std::uint32_t from = 0u;
            std::uint32_t to = 0u;
            float segLen = 0.0f;
            float wStart = 0.001f;
            float wEnd = 0.001f;
            math::vec3 dir{1.0f, 0.0f, 0.0f};
            math::vec3 side{0.0f, 1.0f, 0.0f};
        };

        auto orientEdge = [&](std::uint32_t ei, std::uint32_t startNode) noexcept -> OrientedSeg {
            const auto& ve = validEdges[ei];
            if (ve.from == startNode) {
                return OrientedSeg{ve.from, ve.to, ve.segLen, ve.wFrom, ve.wTo, ve.dir, ve.side};
            }
            return OrientedSeg{ve.to, ve.from, ve.segLen, ve.wTo, ve.wFrom, -ve.dir, -ve.side};
        };

        const float miterCap = std::clamp(params.maxMiterRatio, 1.0f, 6.0f);
        std::vector<OrientedSeg> chain;
        std::vector<math::vec3> jBaseL;
        std::vector<math::vec3> jBaseR;
        std::vector<math::vec3> jTopL;
        std::vector<math::vec3> jTopR;

        auto emitChain = [&](bool isClosed) {
            const std::size_t m = chain.size();
            if (m == 0u) return;
            jBaseL.resize(m + 1u);
            jBaseR.resize(m + 1u);
            jTopL.resize(m + 1u);
            jTopR.resize(m + 1u);

            for (std::size_t k = 0u; k <= m; ++k) {
                if (isClosed && k == m) {
                    jBaseL[m] = jBaseL[0];
                    jBaseR[m] = jBaseR[0];
                    jTopL[m] = jTopL[0];
                    jTopR[m] = jTopR[0];
                    continue;
                }

                const std::uint32_t nodeIdx = (k < m) ? chain[k].from : chain[m - 1u].to;
                const math::vec3 pos = graph.nodes[nodeIdx].position;
                float w0 = 0.001f;
                math::vec3 miterSide{0.0f};

                if (!isClosed && k == 0u) {
                    w0 = chain[0].wStart;
                    miterSide = chain[0].side;
                } else if (!isClosed && k == m) {
                    w0 = chain[m - 1u].wEnd;
                    miterSide = chain[m - 1u].side;
                } else {
                    const OrientedSeg& prevSeg = (k == 0u) ? chain[m - 1u] : chain[k - 1u];
                    const OrientedSeg& nextSeg = chain[k];
                    w0 = 0.5f * (prevSeg.wEnd + nextSeg.wStart);
                    const math::vec3 sumSide = prevSeg.side + nextSeg.side;
                    const float sumLen = glm::length(sumSide);
                    if (sumLen > 1.0e-4f) {
                        const math::vec3 bisector = sumSide / sumLen;
                        const float cosHalf = std::max(1.0e-3f, glm::dot(bisector, nextSeg.side));
                        const float scale = std::clamp(1.0f / cosHalf, 1.0f, miterCap);
                        miterSide = bisector * scale;
                    } else {
                        miterSide = nextSeg.side;
                    }
                }

                const float w1 = w0 * bevel;
                jBaseL[k] = pos + miterSide * w0;
                jBaseR[k] = pos - miterSide * w0;
                jTopL[k] = pos + miterSide * w1 + extN * depth;
                jTopR[k] = pos - miterSide * w1 + extN * depth;
            }

            if (params.capOpenTerminals && !isClosed && degree[chain.front().from] == 1u) {
                const float vStart = params.stampNormalizedArcLengthInUvY
                    ? graph.nodes[chain.front().from].normalizedArcLength
                    : 0.0f;
                const math::vec3 nStart = safeFaceNormal(
                    jBaseR[0] - jBaseL[0], jTopL[0] - jBaseL[0], -chain.front().dir);
                appendQuad(mesh, jBaseL[0], jBaseR[0], jTopR[0], jTopL[0], nStart,
                           {1.0f, vStart}, {0.0f, vStart}, {0.25f, vStart}, {0.75f, vStart},
                           params.vertexColor);
            }

            for (std::size_t i = 0u; i < m; ++i) {
                const auto& seg = chain[i];
                float v0 = params.stampNormalizedArcLengthInUvY
                    ? graph.nodes[seg.from].normalizedArcLength
                    : 0.0f;
                float v1 = params.stampNormalizedArcLengthInUvY
                    ? graph.nodes[seg.to].normalizedArcLength
                    : seg.segLen;
                // Avoid backward UV rewind across the closing segment of a closed loop:
                if (params.stampNormalizedArcLengthInUvY && isClosed && v1 < v0 && v1 <= 1.0e-4f) {
                    v1 = 1.0f;
                }

                // Top cap:
                appendQuad(mesh, jTopR[i], jTopR[i + 1u], jTopL[i + 1u], jTopL[i], extN,
                           {0.25f, v0}, {0.25f, v1}, {0.75f, v1}, {0.75f, v0}, params.vertexColor);

                // Left chamfered flank:
                const math::vec3 nLeft = safeFaceNormal(
                    jBaseL[i + 1u] - jBaseL[i], jTopL[i] - jBaseL[i],
                    glm::normalize(seg.side + extN * 0.25f));
                appendQuad(mesh, jBaseL[i], jTopL[i], jTopL[i + 1u], jBaseL[i + 1u], nLeft,
                           {1.0f, v0}, {0.75f, v0}, {0.75f, v1}, {1.0f, v1}, params.vertexColor);

                // Right chamfered flank:
                const math::vec3 nRight = safeFaceNormal(
                    jTopR[i] - jBaseR[i], jBaseR[i + 1u] - jBaseR[i],
                    glm::normalize(-seg.side + extN * 0.25f));
                appendQuad(mesh, jBaseR[i], jBaseR[i + 1u], jTopR[i + 1u], jTopR[i], nRight,
                           {0.0f, v0}, {0.0f, v1}, {0.25f, v1}, {0.25f, v0}, params.vertexColor);
            }

            if (params.capOpenTerminals && !isClosed && degree[chain.back().to] == 1u) {
                const float vEnd = params.stampNormalizedArcLengthInUvY
                    ? graph.nodes[chain.back().to].normalizedArcLength
                    : chain.back().segLen;
                const math::vec3 nEnd = safeFaceNormal(
                    jBaseL[m] - jBaseR[m], jTopR[m] - jBaseR[m], chain.back().dir);
                appendQuad(mesh, jBaseR[m], jBaseL[m], jTopL[m], jTopR[m], nEnd,
                           {0.0f, vEnd}, {1.0f, vEnd}, {0.75f, vEnd}, {0.25f, vEnd},
                           params.vertexColor);
            }
        };

        std::vector<std::uint8_t> visitedEdge(validEdges.size(), 0u);

        // Pass A: Chains starting at non-weldable endpoints / junctions:
        for (std::uint32_t startNode = 0u; startNode < static_cast<std::uint32_t>(nodeCount); ++startNode) {
            if (degree[startNode] == 0u || isWeldableJoint(startNode)) continue;
            const std::uint32_t begin = incOffsets[startNode];
            const std::uint32_t end = incOffsets[startNode + 1u];
            for (std::uint32_t p = begin; p < end; ++p) {
                std::uint32_t ei = incEdges[p];
                if (visitedEdge[ei]) continue;
                // Prefer walking along natural directed edge orientation when starting at a terminal/junction:
                chain.clear();
                std::uint32_t curNode = startNode;
                while (true) {
                    visitedEdge[ei] = 1u;
                    const OrientedSeg seg = orientEdge(ei, curNode);
                    chain.push_back(seg);
                    const std::uint32_t nextNode = seg.to;
                    if (nextNode == startNode || !isWeldableJoint(nextNode)) break;
                    const std::uint32_t e0 = incEdges[incOffsets[nextNode]];
                    const std::uint32_t e1 = incEdges[incOffsets[nextNode] + 1u];
                    const std::uint32_t nextEi = (e0 == ei) ? e1 : e0;
                    if (visitedEdge[nextEi]) break;
                    curNode = nextNode;
                    ei = nextEi;
                }
                emitChain(/*isClosed=*/chain.size() >= 3u && chain.back().to == chain.front().from &&
                          isWeldableJoint(chain.front().from));
            }
        }

        // Pass B: Remaining pure degree-2 closed cycles:
        for (std::uint32_t seedEi = 0u; seedEi < static_cast<std::uint32_t>(validEdges.size()); ++seedEi) {
            if (visitedEdge[seedEi]) continue;
            chain.clear();
            const std::uint32_t startNode = validEdges[seedEi].from;
            std::uint32_t curNode = startNode;
            std::uint32_t ei = seedEi;
            bool closed = false;
            while (true) {
                visitedEdge[ei] = 1u;
                const OrientedSeg seg = orientEdge(ei, curNode);
                chain.push_back(seg);
                const std::uint32_t nextNode = seg.to;
                if (nextNode == startNode) {
                    closed = (chain.size() >= 3u);
                    break;
                }
                if (!isWeldableJoint(nextNode)) break;
                const std::uint32_t e0 = incEdges[incOffsets[nextNode]];
                const std::uint32_t e1 = incEdges[incOffsets[nextNode] + 1u];
                const std::uint32_t nextEi = (e0 == ei) ? e1 : e0;
                if (visitedEdge[nextEi]) break;
                curNode = nextNode;
                ei = nextEi;
            }
            emitChain(closed);
        }
    }

    // 2. Extrude octagonal bosses for ViaPad / OrganAnchor nodes:
    if (params.includeViaPads && padCount > 0u) {
        math::vec3 ref = (std::abs(extN.y) < 0.9f) ? math::vec3(0, 1, 0) : math::vec3(1, 0, 0);
        const math::vec3 uAxis = glm::normalize(glm::cross(ref, extN));
        const math::vec3 vAxis = glm::normalize(glm::cross(extN, uAxis));

        constexpr int kSides = 8;
        float cosines[kSides]{};
        math::vec3 radials[kSides]{};
        for (int k = 0; k < kSides; ++k) {
            const float a = (2.0f * std::numbers::pi_v<float> * static_cast<float>(k)) / kSides;
            cosines[k] = std::cos(a);
            radials[k] = uAxis * cosines[k] + vAxis * std::sin(a);
        }
        math::vec3 sideNormals[kSides]{};
        for (int k = 0; k < kSides; ++k) {
            sideNormals[k] = glm::normalize(0.5f * (radials[k] + radials[(k + 1) % kSides]) + extN * 0.25f);
        }

        for (const auto& nd : graph.nodes) {
            if (nd.kind != math2B::PatternNodeKind::ViaPad &&
                nd.kind != math2B::PatternNodeKind::OrganAnchor) {
                continue;
            }
            const float r0 = std::max(0.002f, nd.radius * params.widthMultiplier);
            const float r1 = r0 * bevel;
            const float bossDepth = depth * 1.15f;
            const float uvY = params.stampNormalizedArcLengthInUvY ? nd.normalizedArcLength : 0.5f;

            const auto centerIdx = static_cast<std::uint32_t>(mesh.vertices.size());
            mesh.vertices.push_back(scene::Vertex{
                .position = nd.position + extN * bossDepth,
                .normal = extN,
                .uv = {0.5f, uvY},
                .color = params.vertexColor,
                .tangent = {uAxis.x, uAxis.y, uAxis.z, 1.0f},
            });

            std::uint32_t topRing[kSides]{};
            for (int k = 0; k < kSides; ++k) {
                topRing[k] = static_cast<std::uint32_t>(mesh.vertices.size());
                mesh.vertices.push_back(scene::Vertex{
                    .position = nd.position + radials[k] * r1 + extN * bossDepth,
                    .normal = extN,
                    .uv = {0.5f + 0.4f * cosines[k], uvY},
                    .color = params.vertexColor,
                    .tangent = {uAxis.x, uAxis.y, uAxis.z, 1.0f},
                });
            }
            for (int k = 0; k < kSides; ++k) {
                mesh.indices.push_back(centerIdx);
                mesh.indices.push_back(topRing[k]);
                mesh.indices.push_back(topRing[(k + 1) % kSides]);

                const math::vec3 rad0 = radials[k];
                const math::vec3 rad1 = radials[(k + 1) % kSides];
                appendQuad(mesh,
                           nd.position + rad0 * r0,
                           nd.position + rad1 * r0,
                           nd.position + rad1 * r1 + extN * bossDepth,
                           nd.position + rad0 * r1 + extN * bossDepth,
                           sideNormals[k],
                           {0.0f, uvY}, {1.0f, uvY}, {1.0f, uvY}, {0.0f, uvY},
                           params.vertexColor);
            }
        }
    }

    return mesh;
}

scene::MeshData buildZenSandBasinMesh(
    const std::string& name,
    const patterns::ZenSandField& sandField,
    math::vec2 minXZ,
    math::vec2 maxXZ,
    std::uint32_t subdivisionsX,
    std::uint32_t subdivisionsZ,
    float baseElevationY,
    float uvPerMeter) {
    scene::MeshData mesh{};
    mesh.name = name;

    const std::uint32_t nx = std::max(4u, subdivisionsX);
    const std::uint32_t nz = std::max(4u, subdivisionsZ);
    const math::vec2 lo = glm::min(minXZ, maxXZ);
    const math::vec2 hi = glm::max(minXZ, maxXZ);

    reserveGrid(mesh, nx, nz);

    for (std::uint32_t iz = 0; iz <= nz; ++iz) {
        const float fz = static_cast<float>(iz) / static_cast<float>(nz);
        const float z = glm::mix(lo.y, hi.y, fz);
        for (std::uint32_t ix = 0; ix <= nx; ++ix) {
            const float fx = static_cast<float>(ix) / static_cast<float>(nx);
            const float x = glm::mix(lo.x, hi.x, fx);

            const auto s = sandField.evaluate({x, z});
            // Subtle groove-trough self-occlusion + stone-apron contact darkening:
            const float grooveAo = 0.80f + 0.20f * s.ridgeCrest01;
            const float stoneAo = 0.72f + 0.28f * std::clamp(s.stoneSignedDistance / 0.25f, 0.0f, 1.0f);
            const float shade = grooveAo * stoneAo;

            const math::vec3 tang = glm::normalize(math::vec3(1.0f, s.gradient.x, 0.0f));
            mesh.vertices.push_back(scene::Vertex{
                .position = {x, baseElevationY + s.height, z},
                .normal = s.normal,
                .uv = {(x - lo.x) * uvPerMeter, (z - lo.y) * uvPerMeter},
                .color = {shade, shade, shade * 1.01f, 1.0f},
                .tangent = {tang.x, tang.y, tang.z, 1.0f},
            });
        }
    }

    const std::uint32_t stride = nx + 1u;
    for (std::uint32_t iz = 0; iz < nz; ++iz) {
        for (std::uint32_t ix = 0; ix < nx; ++ix) {
            const std::uint32_t i00 = iz * stride + ix;
            const std::uint32_t i10 = i00 + 1u;
            const std::uint32_t i01 = (iz + 1u) * stride + ix;
            const std::uint32_t i11 = i01 + 1u;

            // In right-handed (X right, Y up, Z toward viewer), (i00 -> i01(+Z) -> i11(+X,+Z)) has +Y normal!
            mesh.indices.push_back(i00);
            mesh.indices.push_back(i01);
            mesh.indices.push_back(i11);

            mesh.indices.push_back(i00);
            mesh.indices.push_back(i11);
            mesh.indices.push_back(i10);
        }
    }

    return mesh;
}

scene::MeshData buildZenBoulderMesh(
    const std::string& name,
    const math::vec3& radii,
    std::uint32_t latSegments,
    std::uint32_t lonSegments,
    const SeedTree& seed) {
    scene::MeshData mesh{};
    mesh.name = name;

    const std::uint32_t nLat = std::clamp(latSegments, 6u, 64u);
    const std::uint32_t nLon = std::clamp(lonSegments, 8u, 64u);
    const auto rockSeed = static_cast<std::uint32_t>(seed.child("boulder").key() & 0xFFFFFFFFu);

    auto evalBoulderPoint = [&](float sinT, float cosT, float cosP, float sinP) noexcept -> math::vec3 {
        const math::vec3 u{sinT * cosP, cosT, sinT * sinP};

        // Stratified ridged rock facets:
        const float ridgeA = math2B::ridgedFbm2D({u.x * 1.9f + u.z * 0.7f, u.y * 2.4f}, 3u, rockSeed);
        const float cragBVal = math2B::fbmValue2D({u.z * 2.3f - u.x * 0.9f, u.y * 1.7f}, 3u, rockSeed ^ 0x55AAu);
        const float disp = 0.78f + 0.26f * ridgeA + 0.12f * cragBVal;

        math::vec3 p = u * radii * disp;
        // Seat boulder stably into gravel bed (y >= -0.05 * radii.y, peak around 1.45 * radii.y):
        p.y = std::max(-0.04f * radii.y, p.y + 0.58f * radii.y);
        return p;
    };

    float uCoord[65]{};
    float cosPhi[65]{};
    float sinPhi[65]{};
    for (std::uint32_t j = 0; j <= nLon; ++j) {
        const float u = static_cast<float>(j) / static_cast<float>(nLon);
        const float phi = u * 2.0f * std::numbers::pi_v<float>;
        uCoord[j] = u;
        cosPhi[j] = std::cos(phi);
        sinPhi[j] = std::sin(phi);
    }

    const std::uint32_t stride = nLon + 1u;
    mesh.vertices.resize(static_cast<std::size_t>(nLat + 1u) * stride);

    for (std::uint32_t i = 0; i <= nLat; ++i) {
        const float v = static_cast<float>(i) / static_cast<float>(nLat);
        const float theta = v * std::numbers::pi_v<float>;
        const float sinT = std::sin(theta);
        const float cosT = std::cos(theta);
        for (std::uint32_t j = 0; j <= nLon; ++j) {
            const float u = uCoord[j];
            const math::vec3 p = evalBoulderPoint(sinT, cosT, cosPhi[j], sinPhi[j]);
            const float ao = std::clamp(0.65f + 0.35f * (p.y / std::max(0.05f, radii.y)), 0.55f, 1.05f);
            mesh.vertices[static_cast<std::size_t>(i) * stride + j] = scene::Vertex{
                .position = p,
                .normal = {0.0f, 1.0f, 0.0f},
                .uv = {u * 2.0f, v * 1.5f},
                .color = {ao, ao, ao, 1.0f},
            };
        }
    }

    mesh.indices.reserve(static_cast<std::size_t>(nLat) * nLon * 6u);
    for (std::uint32_t i = 0; i < nLat; ++i) {
        for (std::uint32_t j = 0; j < nLon; ++j) {
            const std::uint32_t i00 = i * stride + j;
            const std::uint32_t i01 = i00 + 1u;
            const std::uint32_t i10 = (i + 1u) * stride + j;
            const std::uint32_t i11 = i10 + 1u;

            // Outward sphere winding:
            mesh.indices.push_back(i00);
            mesh.indices.push_back(i01);
            mesh.indices.push_back(i11);

            mesh.indices.push_back(i00);
            mesh.indices.push_back(i11);
            mesh.indices.push_back(i10);
        }
    }

    // Recompute smooth area-weighted vertex normals from actual displaced facets:
    std::vector<math::vec3> accumN(mesh.vertices.size(), math::vec3(0.0f));
    for (std::size_t k = 0; k + 2u < mesh.indices.size(); k += 3u) {
        const std::uint32_t ia = mesh.indices[k];
        const std::uint32_t ib = mesh.indices[k + 1u];
        const std::uint32_t ic = mesh.indices[k + 2u];
        const math::vec3 fn = glm::cross(
            mesh.vertices[ib].position - mesh.vertices[ia].position,
            mesh.vertices[ic].position - mesh.vertices[ia].position);
        accumN[ia] += fn;
        accumN[ib] += fn;
        accumN[ic] += fn;
    }
    for (std::size_t v = 0; v < mesh.vertices.size(); ++v) {
        const float len = glm::length(accumN[v]);
        mesh.vertices[v].normal = (len > 1.0e-8f) ? (accumN[v] / len) : math::vec3(0.0f, 1.0f, 0.0f);
    }

    return mesh;
}

} // namespace mgfx::procedural2B::geometry
