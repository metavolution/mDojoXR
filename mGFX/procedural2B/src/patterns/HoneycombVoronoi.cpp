#include "mgfx/procedural2B/patterns/HoneycombVoronoi.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <unordered_map>
#include <utility>

#include "mgfx/procedural2B/math/ScalarField2D.h"
#include "mgfx/procedural2B/math/SdfPrimitives.h"

namespace mgfx::procedural2B::patterns {

namespace {

[[nodiscard]] math::vec3 lift2D(const math::vec2& p, bool useXZ, float planeCoord) noexcept {
    return useXZ ? math::vec3(p.x, planeCoord, p.y) : math::vec3(p.x, p.y, planeCoord);
}

// Half-plane polygon clipper: keeps {x | dot(x - mid, inwardNormal) >= 0}.
void clipPolygonHalfPlane(
    const std::vector<math::vec2>& poly,
    const math::vec2& mid,
    const math::vec2& inwardNormal,
    std::vector<math::vec2>& out) {
    out.clear();
    if (poly.empty()) return;
    if (out.capacity() < poly.size() + 2u) {
        out.reserve(poly.size() + 2u);
    }

    auto eval = [&](const math::vec2& v) noexcept {
        return glm::dot(v - mid, inwardNormal);
    };

    math::vec2 prev = poly.back();
    float prevD = eval(prev);

    for (const math::vec2& cur : poly) {
        const float curD = eval(cur);
        if (curD >= 0.0f) {
            if (prevD < 0.0f) {
                const float t = prevD / (prevD - curD);
                out.push_back(prev + (cur - prev) * t);
            }
            out.push_back(cur);
        } else if (prevD >= 0.0f) {
            const float t = prevD / (prevD - curD);
            out.push_back(prev + (cur - prev) * t);
        }
        prev = cur;
        prevD = curD;
    }
}

[[nodiscard]] math::vec2 polygonCentroid(const std::vector<math::vec2>& poly) noexcept {
    if (poly.empty()) return math::vec2(0.0f);
    if (poly.size() < 3u) return poly.front();
    float area2 = 0.0f;
    math::vec2 c{0.0f};
    for (std::size_t i = 0; i < poly.size(); ++i) {
        const math::vec2& a = poly[i];
        const math::vec2& b = poly[(i + 1u) % poly.size()];
        const float cross = a.x * b.y - b.x * a.y;
        area2 += cross;
        c += (a + b) * cross;
    }
    if (std::abs(area2) <= 1.0e-8f) {
        math::vec2 avg{0.0f};
        for (const auto& p : poly) avg += p;
        return avg / static_cast<float>(poly.size());
    }
    return c / (3.0f * area2);
}

struct QuantizedVertexDedup {
    float invCell = 2000.0f;
    std::unordered_map<std::uint64_t, std::uint32_t> table;

    [[nodiscard]] std::uint32_t getOrAdd(math2B::PatternGraph& g,
                                         const math::vec2& p,
                                         bool useXZ,
                                         float planeCoord,
                                         float radius,
                                         math2B::PatternNodeKind kind = math2B::PatternNodeKind::Junction) {
        const auto qx = static_cast<std::int32_t>(std::lround(p.x * invCell));
        const auto qy = static_cast<std::int32_t>(std::lround(p.y * invCell));
        const std::uint64_t key =
            (static_cast<std::uint64_t>(static_cast<std::uint32_t>(qx)) << 32u) |
            static_cast<std::uint64_t>(static_cast<std::uint32_t>(qy));
        const auto it = table.find(key);
        if (it != table.end()) return it->second;

        const std::uint32_t idx = g.addNode(math2B::PatternNode{
            .position = lift2D(p, useXZ, planeCoord),
            .radius = radius,
            .kind = kind,
        });
        table.emplace(key, idx);
        return idx;
    }
};

struct UndirectedEdgeDedup {
    std::unordered_map<std::uint64_t, std::uint32_t> table;

    void addUnique(math2B::PatternGraph& g,
                   std::uint32_t a,
                   std::uint32_t b,
                   float flow = 1.0f,
                   std::uint16_t netId = 0u) {
        if (a == b) return;
        const std::uint32_t lo = std::min(a, b);
        const std::uint32_t hi = std::max(a, b);
        const std::uint64_t key = (static_cast<std::uint64_t>(lo) << 32u) | hi;
        if (table.find(key) != table.end()) return;
        const std::uint32_t e = g.addEdge(lo, hi, flow, netId);
        table.emplace(key, e);
    }
};

} // namespace

// Only factory-created snapshots are used; their contents cannot be edited
// through the public field. Public vectors remain available to existing callers.
struct CellularPatternField::PreparedVoronoi {
    std::vector<math::vec2> sites;
    std::vector<std::uint32_t> offsets;
    std::vector<VoronoiBisector2D> bisectors;
};

void CellularPatternField::copySdfStateFrom(const CellularPatternField& other) {
    params = other.params;
    voronoiSites = other.voronoiSites;
    siteRandom01 = other.siteRandom01;
    preparedVoronoi_ = other.preparedVoronoi_;
    std::vector<std::uint32_t>{}.swap(voronoiBisectorOffsets);
    std::vector<VoronoiBisector2D>{}.swap(voronoiBisectors);
}

CellularSdfSample2D CellularPatternField::evaluateSdf2D(const math::vec2& p) const noexcept {
    CellularSdfSample2D out{};
    const float rib = std::max(1.0e-4f, params.ribHalfWidth);

    if (params.mode == CellularPatternMode::LloydVoronoi) {
        if (voronoiSites.empty()) return out;
        float d1Sq = std::numeric_limits<float>::max();
        std::size_t bestIdx = 0u;
        bool snapshotMatches = preparedVoronoi_ &&
            preparedVoronoi_->sites.size() == voronoiSites.size();
        for (std::size_t i = 0; i < voronoiSites.size(); ++i) {
            if (snapshotMatches) {
                const math::vec2& site = voronoiSites[i];
                const math::vec2& saved = preparedVoronoi_->sites[i];
                // Also distinguish signed zero: it can affect later arithmetic.
                if (site.x != saved.x || site.y != saved.y ||
                    (site.x == 0.0f && std::signbit(site.x) != std::signbit(saved.x)) ||
                    (site.y == 0.0f && std::signbit(site.y) != std::signbit(saved.y))) {
                    snapshotMatches = false;
                }
            }
            const math::vec2 diff = p - voronoiSites[i];
            const float dSq = glm::dot(diff, diff);
            if (dSq < d1Sq) {
                d1Sq = dSq;
                bestIdx = i;
            }
        }
        // True Euclidean distance to closest Voronoi bisector hyperplane:
        float borderDist = std::numeric_limits<float>::max();
        std::uint32_t begin = 0u;
        std::uint32_t end = 0u;
        if (snapshotMatches && preparedVoronoi_->offsets.size() == voronoiSites.size() + 1u) {
            begin = preparedVoronoi_->offsets[bestIdx];
            end = preparedVoronoi_->offsets[bestIdx + 1u];
            snapshotMatches = begin <= end && end <= preparedVoronoi_->bisectors.size();
        } else {
            snapshotMatches = false;
        }
        if (snapshotMatches) {
            for (std::uint32_t k = begin; k < end; ++k) {
                const VoronoiBisector2D& b = preparedVoronoi_->bisectors[k];
                const float dPlane = glm::dot(b.mid - p, b.unitDir);
                borderDist = std::min(borderDist, dPlane);
            }
        } else {
            const math::vec2 s1 = voronoiSites[bestIdx];
            for (std::size_t i = 0; i < voronoiSites.size(); ++i) {
                if (i == bestIdx) continue;
                const math::vec2 s2 = voronoiSites[i];
                const math::vec2 dir = s2 - s1;
                const float len = glm::length(dir);
                if (len <= 1.0e-6f) continue;
                const math::vec2 mid = 0.5f * (s1 + s2);
                const float dPlane = glm::dot(mid - p, dir / len);
                borderDist = std::min(borderDist, dPlane);
            }
        }
        out.ribSignedDistance = borderDist - rib;
        out.cellCenterDistance = std::sqrt(d1Sq);
        out.cellId = static_cast<std::uint32_t>(bestIdx);
        out.cellRandom01 = bestIdx < siteRandom01.size() ? siteRandom01[bestIdx] : 0.5f;
        return out;
    }

    // Structured Hexagonal / Kumiko modes:
    const float R = std::max(1.0e-3f, params.hexRadius);
    const math2B::HexCellSample hex = math2B::sampleHexLattice2D(p, R);
    const std::uint32_t h = math2B::hash2D(hex.axial.x, hex.axial.y, 0x2BCE11u);
    out.cellId = h;
    out.cellRandom01 = static_cast<float>(h & 0xFFFFu) * (1.0f / 65536.0f);
    out.cellCenterDistance = glm::length(hex.localPos);

    if (params.mode == CellularPatternMode::AxialHoneycomb) {
        out.ribSignedDistance = hex.edgeDistance - rib;
    } else if (params.mode == CellularPatternMode::KumikoAsanoha) {
        out.ribSignedDistance = math2B::sdfKumikoAsanoha2D(hex, R, rib);
    } else {
        // Kumiko Kikko: outer hex rib + nested inner hex ring + 6 vertex bridge spokes
        const float outerRib = hex.edgeDistance - rib;
        const float innerWall = std::abs(hex.edgeDistance - hex.radialApothem * 0.46f) - rib * 0.75f;
        const math::vec2 folded = math2B::foldDihedral2D(hex.localPos, 6u);
        const float spokeBridge =
            math2B::sdfSegment2D(folded, {R * 0.54f, 0.0f}, {R, 0.0f}).distance - rib * 0.72f;
        out.ribSignedDistance = std::min({outerRib, innerWall, spokeBridge});
    }
    return out;
}

CellularPatternField generateHoneycombVoronoi(
    const HoneycombVoronoiParams& params,
    const SeedTree& seed) {
    CellularPatternField field;
    field.params = params;

    const math::vec2 domMin = glm::min(params.domainMin, params.domainMax);
    const math::vec2 domMax = glm::max(params.domainMin, params.domainMax);
    const math::vec2 domSpan = glm::max(domMax - domMin, math::vec2(1.0e-3f));
    const float ribR = std::max(1.0e-4f, params.ribHalfWidth);

    QuantizedVertexDedup vDedup{};
    UndirectedEdgeDedup eDedup{};

    if (params.mode == CellularPatternMode::LloydVoronoi) {
        const float activeFrac = std::clamp(params.activeFraction, 0.15f, 1.0f);
        SeedStream siteRng = seed.child("voronoi_sites").stream();
        const SeedTree rankTree = seed.child("voronoi_rank");

        field.voronoiSites.reserve(std::max<std::size_t>(2u, params.voronoiSiteCount));
        field.siteRandom01.reserve(std::max<std::size_t>(2u, params.voronoiSiteCount));
        for (std::uint32_t i = 0; i < params.voronoiSiteCount; ++i) {
            const math::vec2 p{
                domMin.x + domSpan.x * siteRng.range(0.04f, 0.96f),
                domMin.y + domSpan.y * siteRng.range(0.04f, 0.96f),
            };
            const float rnd = siteRng.nextFloat01();
            if (rankTree.densityRank(i) <= activeFrac) {
                field.voronoiSites.push_back(p);
                field.siteRandom01.push_back(rnd);
            }
        }
        if (field.voronoiSites.size() < 2u) {
            field.voronoiSites.push_back(0.5f * (domMin + domMax));
            field.siteRandom01.push_back(0.5f);
        }

        const std::vector<math::vec2> domainBox = {
            {domMin.x, domMin.y},
            {domMax.x, domMin.y},
            {domMax.x, domMax.y},
            {domMin.x, domMax.y},
        };

        std::vector<math::vec2> clipCell;
        std::vector<math::vec2> clipScratch;
        clipCell.reserve(16u);
        clipScratch.reserve(16u);

        auto computeVoronoiPolys = [&](const std::vector<math::vec2>& sites,
                                       std::vector<std::vector<math::vec2>>& polys) {
            polys.resize(sites.size());
            for (std::size_t i = 0; i < sites.size(); ++i) {
                clipCell.assign(domainBox.begin(), domainBox.end());
                for (std::size_t j = 0; j < sites.size(); ++j) {
                    if (i == j) continue;
                    const math::vec2 diff = sites[i] - sites[j];
                    const float len = glm::length(diff);
                    if (len <= 1.0e-6f) continue;
                    const math::vec2 mid = 0.5f * (sites[i] + sites[j]);
                    clipPolygonHalfPlane(clipCell, mid, diff / len, clipScratch);
                    std::swap(clipCell, clipScratch);
                    if (clipCell.empty()) break;
                }
                polys[i].assign(clipCell.begin(), clipCell.end());
            }
        };

        // Lloyd centroidal Voronoi relaxation:
        std::vector<std::vector<math::vec2>> polys;
        for (std::uint32_t step = 0; step <= params.lloydRelaxationSteps; ++step) {
            computeVoronoiPolys(field.voronoiSites, polys);
            if (step < params.lloydRelaxationSteps) {
                for (std::size_t i = 0; i < field.voronoiSites.size(); ++i) {
                    if (polys[i].size() >= 3u) {
                        field.voronoiSites[i] = glm::clamp(polygonCentroid(polys[i]), domMin, domMax);
                    }
                }
            }
        }

        // Precompute CSR Voronoi bisector hyperplanes so evaluateSdf2D avoids per-texel sqrt/division:
        const std::size_t siteCount = field.voronoiSites.size();
        field.voronoiBisectorOffsets.resize(siteCount + 1u, 0u);
        field.voronoiBisectors.reserve(siteCount > 1u ? siteCount * (siteCount - 1u) : 0u);
        for (std::size_t i = 0; i < siteCount; ++i) {
            field.voronoiBisectorOffsets[i] = static_cast<std::uint32_t>(field.voronoiBisectors.size());
            const math::vec2 s1 = field.voronoiSites[i];
            for (std::size_t j = 0; j < siteCount; ++j) {
                if (j == i) continue;
                const math::vec2 s2 = field.voronoiSites[j];
                const math::vec2 dir = s2 - s1;
                const float len = glm::length(dir);
                if (len <= 1.0e-6f) continue;
                field.voronoiBisectors.push_back(VoronoiBisector2D{
                    .mid = 0.5f * (s1 + s2),
                    .unitDir = dir / len,
                });
            }
        }
        field.voronoiBisectorOffsets[siteCount] = static_cast<std::uint32_t>(field.voronoiBisectors.size());
        if (field.voronoiBisectors.size() <= std::numeric_limits<std::uint32_t>::max()) {
            field.preparedVoronoi_ = std::make_shared<const CellularPatternField::PreparedVoronoi>(
                CellularPatternField::PreparedVoronoi{
                    field.voronoiSites, field.voronoiBisectorOffsets, field.voronoiBisectors});
        }

        vDedup.table.reserve(siteCount * 4u + 8u);
        eDedup.table.reserve(siteCount * 4u + 8u);
        std::vector<std::uint32_t> cornerNodes;
        cornerNodes.reserve(16u);

        // Populate PatternGraph cells & deduplicated border edges:
        for (std::size_t i = 0; i < polys.size(); ++i) {
            const auto& poly = polys[i];
            if (poly.size() < 3u) continue;

            math2B::PatternCell pCell{};
            pCell.centroid = field.voronoiSites[i];
            pCell.inradius = ribR;
            pCell.cellId = static_cast<std::uint32_t>(i);
            pCell.phaseGroup = static_cast<std::uint8_t>(i & 0x3u);
            pCell.polygon = poly;

            cornerNodes.clear();
            for (const math::vec2& v : poly) {
                const std::uint32_t nIdx = vDedup.getOrAdd(
                    field.graph, v, params.embedOnXZPlane, params.planeCoord, ribR);
                if (cornerNodes.empty() || cornerNodes.back() != nIdx) {
                    cornerNodes.push_back(nIdx);
                }
            }
            if (cornerNodes.size() >= 3u) {
                for (std::size_t k = 0; k < cornerNodes.size(); ++k) {
                    const std::uint32_t a = cornerNodes[k];
                    const std::uint32_t b = cornerNodes[(k + 1u) % cornerNodes.size()];
                    eDedup.addUnique(field.graph, a, b, field.siteRandom01[i]);
                }
                field.graph.cells.push_back(std::move(pCell));
            }
        }
    } else {
        // Axial hexagonal lattice + optional Kumiko Asanoha / Kikko internal fretwork:
        const float R = std::max(1.0e-3f, params.hexRadius);
        constexpr float kSqrt3 = 1.7320508075688772f;
        const float dx = 1.5f * R;
        const float dy = kSqrt3 * R;

        math::vec2 hexOffset[6]{};
        math::vec2 innerOffset[6]{};
        for (int k = 0; k < 6; ++k) {
            const float angle = (std::numbers::pi_v<float> / 3.0f) * static_cast<float>(k);
            const math::vec2 unitHex{std::cos(angle), std::sin(angle)};
            hexOffset[k] = R * unitHex;
            innerOffset[k] = (0.54f * R) * unitHex;
        }

        const auto qMin = static_cast<std::int32_t>(std::floor((domMin.x - R) / dx)) - 1;
        const auto qMax = static_cast<std::int32_t>(std::ceil((domMax.x + R) / dx)) + 1;
        const auto estCols = static_cast<std::size_t>(std::max<std::int32_t>(1, qMax - qMin + 1));
        const auto estRows = static_cast<std::size_t>(std::max<std::int32_t>(1, static_cast<std::int32_t>(std::ceil(domSpan.y / dy)) + 3));
        const std::size_t estCells = std::min<std::size_t>(65536u, estCols * estRows);
        vDedup.table.reserve(estCells * 4u + 16u);
        eDedup.table.reserve(estCells * 6u + 16u);

        for (std::int32_t q = qMin; q <= qMax; ++q) {
            const float cx = dx * static_cast<float>(q);
            const float yOffset = 0.5f * dy * static_cast<float>(q);
            const auto rMin = static_cast<std::int32_t>(std::floor((domMin.y - R - yOffset) / dy)) - 1;
            const auto rMax = static_cast<std::int32_t>(std::ceil((domMax.y + R - yOffset) / dy)) + 1;

            for (std::int32_t r = rMin; r <= rMax; ++r) {
                const math::vec2 center{cx, dy * static_cast<float>(r) + yOffset};
                if (center.x + R < domMin.x || center.x - R > domMax.x ||
                    center.y + R < domMin.y || center.y - R > domMax.y) {
                    continue;
                }

                const std::uint32_t cellHash = math2B::hash2D(q, r, static_cast<std::uint32_t>(seed.key()));
                const float cellFlow = 0.45f + 0.55f * static_cast<float>(cellHash & 0xFFu) / 255.0f;
                const auto cellNet = static_cast<std::uint16_t>(cellHash & 0x7u);

                math2B::PatternCell pCell{};
                pCell.centroid = center;
                pCell.inradius = 0.5f * kSqrt3 * R;
                pCell.cellId = cellHash;
                pCell.phaseGroup = static_cast<std::uint8_t>(cellHash & 0x3u);
                pCell.polygon.reserve(6u);

                std::uint32_t corners[6]{};
                for (int k = 0; k < 6; ++k) {
                    const math::vec2 v = center + hexOffset[k];
                    corners[k] = vDedup.getOrAdd(
                        field.graph, v, params.embedOnXZPlane, params.planeCoord, ribR);
                    pCell.polygon.push_back(v);
                }
                for (int k = 0; k < 6; ++k) {
                    eDedup.addUnique(field.graph, corners[k], corners[(k + 1) % 6], cellFlow, cellNet);
                }

                if (params.mode == CellularPatternMode::KumikoAsanoha) {
                    const std::uint32_t cIdx = vDedup.getOrAdd(
                        field.graph, center, params.embedOnXZPlane, params.planeCoord,
                        ribR * 0.85f, math2B::PatternNodeKind::Junction);
                    for (int k = 0; k < 6; ++k) {
                        eDedup.addUnique(field.graph, cIdx, corners[k], cellFlow * 0.85f, cellNet);
                        // Sub-triangle barycenter star ribs:
                        const math::vec2 v0 = center + hexOffset[k];
                        const math::vec2 v1 = center + hexOffset[(k + 1) % 6];
                        const math::vec2 bary = (center + v0 + v1) / 3.0f;
                        const std::uint32_t bIdx = vDedup.getOrAdd(
                            field.graph, bary, params.embedOnXZPlane, params.planeCoord, ribR * 0.65f);
                        eDedup.addUnique(field.graph, bIdx, cIdx, cellFlow * 0.7f, cellNet);
                        eDedup.addUnique(field.graph, bIdx, corners[k], cellFlow * 0.7f, cellNet);
                        eDedup.addUnique(field.graph, bIdx, corners[(k + 1) % 6], cellFlow * 0.7f, cellNet);
                    }
                } else if (params.mode == CellularPatternMode::KumikoKikko) {
                    std::uint32_t inner[6]{};
                    for (int k = 0; k < 6; ++k) {
                        const math::vec2 v = center + innerOffset[k];
                        inner[k] = vDedup.getOrAdd(
                            field.graph, v, params.embedOnXZPlane, params.planeCoord, ribR * 0.75f);
                    }
                    for (int k = 0; k < 6; ++k) {
                        eDedup.addUnique(field.graph, inner[k], inner[(k + 1) % 6], cellFlow * 0.9f, cellNet);
                        eDedup.addUnique(field.graph, inner[k], corners[k], cellFlow * 0.8f, cellNet);
                    }
                }

                field.graph.cells.push_back(std::move(pCell));
            }
        }
    }

    if (params.strictGraphContract && !field.graph.declareNetworkContract(
        seed.child("cellular-graph-v1").key(), math2B::PatternTopologyKind::PolygonalCells, params.graphUnits))
        throw std::invalid_argument("cellular graph contract rejected");
    field.graph.buildSpatialIndex2D(domMin, domMax, 48u, params.embedOnXZPlane);
    return field;
}

} // namespace mgfx::procedural2B::patterns
