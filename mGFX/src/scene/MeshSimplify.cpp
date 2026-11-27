#include "mgfx/scene/MeshSimplify.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <queue>
#include <stdexcept>
#include <unordered_map>

namespace mgfx::scene {
namespace {

struct V3 { double x = 0, y = 0, z = 0; };
V3 sub(V3 a, V3 b) noexcept { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 cross(V3 a, V3 b) noexcept {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
double dot(V3 a, V3 b) noexcept { return a.x * b.x + a.y * b.y + a.z * b.z; }
double length(V3 a) noexcept { return std::sqrt(dot(a, a)); }

// Symmetric 4x4 plane quadric plus accumulated weight (area units).
struct Quadric {
    double a2 = 0, ab = 0, ac = 0, ad = 0, b2 = 0, bc = 0, bd = 0, c2 = 0, cd = 0, d2 = 0, w = 0;
    void addPlane(V3 n, double d, double weight) noexcept {
        a2 += weight * n.x * n.x; ab += weight * n.x * n.y; ac += weight * n.x * n.z;
        ad += weight * n.x * d;   b2 += weight * n.y * n.y; bc += weight * n.y * n.z;
        bd += weight * n.y * d;   c2 += weight * n.z * n.z; cd += weight * n.z * d;
        d2 += weight * d * d;     w += weight;
    }
    void add(const Quadric& o) noexcept {
        a2 += o.a2; ab += o.ab; ac += o.ac; ad += o.ad; b2 += o.b2; bc += o.bc;
        bd += o.bd; c2 += o.c2; cd += o.cd; d2 += o.d2; w += o.w;
    }
    [[nodiscard]] double eval(V3 p) const noexcept {
        return a2 * p.x * p.x + 2 * ab * p.x * p.y + 2 * ac * p.x * p.z + 2 * ad * p.x +
               b2 * p.y * p.y + 2 * bc * p.y * p.z + 2 * bd * p.y +
               c2 * p.z * p.z + 2 * cd * p.z + d2;
    }
};

struct PositionKey {
    std::uint32_t x, y, z;
    bool operator==(const PositionKey&) const noexcept = default;
};
struct PositionKeyHash {
    std::size_t operator()(const PositionKey& k) const noexcept {
        std::uint64_t h = k.x * 0x9E3779B97F4A7C15ull;
        h ^= (k.y + 0x7F4A7C159E3779B9ull + (h << 6) + (h >> 2));
        h ^= (k.z + 0x94D049BB133111EBull + (h << 6) + (h >> 2));
        return static_cast<std::size_t>(h);
    }
};
std::uint32_t floatKey(float v) noexcept {
    if (v == 0.0f) v = 0.0f; // -0 and +0 are the same position.
    std::uint32_t bits;
    std::memcpy(&bits, &v, sizeof(bits));
    return bits;
}

struct Candidate {
    double cost;
    std::uint32_t from, to, fromVersion, toVersion;
    bool operator>(const Candidate& o) const noexcept { return cost > o.cost; }
};

constexpr double kBorderWeight = 4.0;

} // namespace

MeshSimplifyResult simplifyMeshIndices(
    const float* positions, std::size_t vertexCount, std::size_t positionStrideBytes,
    std::span<const std::uint32_t> indices, const MeshSimplifyOptions& options) {
    if (!std::isfinite(options.targetTriangleRatio) || options.targetTriangleRatio <= 0.0f ||
        options.targetTriangleRatio > 1.0f || !std::isfinite(options.maxRelativeError) ||
        options.maxRelativeError < 0.0f)
        throw std::invalid_argument("simplifyMeshIndices: invalid options");
    if (indices.size() % 3 != 0)
        throw std::invalid_argument("simplifyMeshIndices: index count is not a triangle list");
    if (vertexCount >= std::numeric_limits<std::uint32_t>::max() ||
        indices.size() / 3 >= std::numeric_limits<std::uint32_t>::max())
        throw std::invalid_argument("simplifyMeshIndices: mesh exceeds 32-bit limits");
    if (vertexCount != 0 && (positions == nullptr || positionStrideBytes < 3 * sizeof(float)))
        throw std::invalid_argument("simplifyMeshIndices: invalid position stream");

    MeshSimplifyResult result;
    result.sourceTriangles = static_cast<std::uint32_t>(indices.size() / 3);
    if (indices.empty()) return result;
    if (vertexCount == 0)
        throw std::invalid_argument("simplifyMeshIndices: index out of range");

    // Positions -> bit-identical position groups (wedges share a group).
    const auto* bytes = reinterpret_cast<const unsigned char*>(positions);
    std::vector<std::uint32_t> group(vertexCount);
    std::vector<V3> groupPosition;
    groupPosition.reserve(vertexCount);
    std::unordered_map<PositionKey, std::uint32_t, PositionKeyHash> groupOf;
    groupOf.reserve(vertexCount);
    V3 lo{std::numeric_limits<double>::max(), std::numeric_limits<double>::max(),
          std::numeric_limits<double>::max()};
    V3 hi{-lo.x, -lo.y, -lo.z};
    for (std::size_t v = 0; v < vertexCount; ++v) {
        float p[3];
        std::memcpy(p, bytes + v * positionStrideBytes, sizeof(p));
        if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2]))
            throw std::invalid_argument("simplifyMeshIndices: non-finite position");
        const PositionKey key{floatKey(p[0]), floatKey(p[1]), floatKey(p[2])};
        const auto [it, inserted] =
            groupOf.try_emplace(key, static_cast<std::uint32_t>(groupPosition.size()));
        if (inserted) groupPosition.push_back({p[0], p[1], p[2]});
        group[v] = it->second;
        lo = {std::min(lo.x, double(p[0])), std::min(lo.y, double(p[1])), std::min(lo.z, double(p[2]))};
        hi = {std::max(hi.x, double(p[0])), std::max(hi.y, double(p[1])), std::max(hi.z, double(p[2]))};
    }
    const double radius = 0.5 * length(sub(hi, lo));
    const std::size_t groupCount = groupPosition.size();

    // Live triangle soup in vertex space; degenerate (in group space) dropped.
    std::vector<std::array<std::uint32_t, 3>> tris;
    tris.reserve(indices.size() / 3);
    for (std::size_t i = 0; i < indices.size(); i += 3) {
        const std::uint32_t a = indices[i], b = indices[i + 1], c = indices[i + 2];
        if (a >= vertexCount || b >= vertexCount || c >= vertexCount)
            throw std::invalid_argument("simplifyMeshIndices: index out of range");
        if (group[a] == group[b] || group[b] == group[c] || group[a] == group[c]) continue;
        tris.push_back({a, b, c});
    }
    std::vector<std::uint8_t> dead(tris.size(), 0);
    std::vector<std::vector<std::uint32_t>> groupTris(groupCount);
    // `quadric` (area-weighted) orders collapses; `metric` (unit weight per
    // plane) bounds error: sum d^2 >= max d^2 over every merged source plane,
    // so the reported/capped error is conservative rather than an RMS mean.
    std::vector<Quadric> quadric(groupCount), metric(groupCount);
    std::unordered_map<std::uint64_t, std::uint32_t> edgeUse;
    edgeUse.reserve(tris.size() * 2);
    const auto edgeKey = [](std::uint32_t a, std::uint32_t b) noexcept {
        if (a > b) std::swap(a, b);
        return (std::uint64_t(a) << 32) | b;
    };
    std::vector<V3> triNormal(tris.size());
    for (std::uint32_t t = 0; t < tris.size(); ++t) {
        const std::uint32_t g[3]{group[tris[t][0]], group[tris[t][1]], group[tris[t][2]]};
        const V3 p0 = groupPosition[g[0]], p1 = groupPosition[g[1]], p2 = groupPosition[g[2]];
        V3 n = cross(sub(p1, p0), sub(p2, p0));
        const double len = length(n);
        if (len > 0.0) {
            n = {n.x / len, n.y / len, n.z / len};
            const double d = -dot(n, p0);
            for (std::uint32_t k : g) {
                quadric[k].addPlane(n, d, 0.5 * len);
                metric[k].addPlane(n, d, 1.0);
            }
        }
        triNormal[t] = n;
        for (int e = 0; e < 3; ++e) {
            groupTris[g[e]].push_back(t);
            ++edgeUse[edgeKey(g[e], g[(e + 1) % 3])];
        }
    }

    std::vector<std::uint8_t> border(groupCount, 0), locked(groupCount, 0);
    for (std::uint32_t t = 0; t < tris.size(); ++t) {
        const std::uint32_t g[3]{group[tris[t][0]], group[tris[t][1]], group[tris[t][2]]};
        for (int e = 0; e < 3; ++e) {
            const std::uint32_t ga = g[e], gb = g[(e + 1) % 3];
            const std::uint32_t uses = edgeUse[edgeKey(ga, gb)];
            if (uses > 2) { locked[ga] = locked[gb] = 1; continue; } // Non-manifold.
            if (uses != 1) continue;
            border[ga] = border[gb] = 1;
            // Perpendicular constraint plane keeps an open boundary in place.
            const V3 pa = groupPosition[ga], pb = groupPosition[gb];
            const V3 edge = sub(pb, pa);
            V3 n = cross(edge, triNormal[t]);
            const double len = length(n);
            if (len <= 0.0) continue;
            n = {n.x / len, n.y / len, n.z / len};
            const double weight = kBorderWeight * dot(edge, edge);
            quadric[ga].addPlane(n, -dot(n, pa), weight);
            quadric[gb].addPlane(n, -dot(n, pa), weight);
            metric[ga].addPlane(n, -dot(n, pa), 1.0);
            metric[gb].addPlane(n, -dot(n, pa), 1.0);
        }
    }
    if (options.lockBorders)
        for (std::size_t g = 0; g < groupCount; ++g) locked[g] |= border[g];

    std::vector<std::uint8_t> alive(groupCount, 1);
    std::vector<std::uint32_t> version(groupCount, 0);
    const double maxError = double(options.maxRelativeError) * radius;
    const double maxErrorSq = maxError * maxError;

    const auto cost = [&](std::uint32_t from, std::uint32_t to) noexcept {
        Quadric q = quadric[from];
        q.add(quadric[to]);
        const double e = std::max(0.0, q.eval(groupPosition[to]));
        return q.w > 0.0 ? e / q.w : e;
    };
    const auto boundSq = [&](std::uint32_t from, std::uint32_t to) noexcept {
        Quadric q = metric[from];
        q.add(metric[to]);
        return std::max(0.0, q.eval(groupPosition[to]));
    };
    std::priority_queue<Candidate, std::vector<Candidate>, std::greater<>> heap;
    const auto push = [&](std::uint32_t from, std::uint32_t to) {
        if (locked[from] || !alive[from] || !alive[to]) return;
        heap.push({cost(from, to), from, to, version[from], version[to]});
    };
    for (const auto& [key, uses] : edgeUse) {
        (void)uses;
        const auto a = static_cast<std::uint32_t>(key >> 32);
        const auto b = static_cast<std::uint32_t>(key & 0xFFFFFFFFu);
        push(a, b);
        push(b, a);
    }

    std::size_t live = tris.size();
    const auto target = static_cast<std::size_t>(
        std::ceil(double(options.targetTriangleRatio) * double(tris.size())));
    double acceptedErrorSq = 0.0;
    const auto groupsOf = [&](std::uint32_t t) noexcept {
        return std::array<std::uint32_t, 3>{group[tris[t][0]], group[tris[t][1]], group[tris[t][2]]};
    };
    const auto compact = [&](std::uint32_t g) {
        auto& list = groupTris[g];
        list.erase(std::remove_if(list.begin(), list.end(),
                                  [&](std::uint32_t t) { return dead[t] != 0; }),
                   list.end());
        std::sort(list.begin(), list.end());
        list.erase(std::unique(list.begin(), list.end()), list.end());
    };

    std::vector<std::uint32_t> neighborsA, neighborsB, common;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> wedgeMap;
    const auto tryCollapse = [&](std::uint32_t A, std::uint32_t B) -> bool {
        compact(A);
        compact(B);
        neighborsA.clear(); neighborsB.clear(); wedgeMap.clear();
        std::uint32_t edgeTris = 0;
        for (std::uint32_t t : groupTris[A]) {
            const auto g = groupsOf(t);
            if (g[0] == B || g[1] == B || g[2] == B) ++edgeTris;
            for (std::uint32_t k : g) if (k != A && k != B) neighborsA.push_back(k);
        }
        if (edgeTris == 0) return false;                // No longer adjacent.
        if (border[A] && edgeTris != 1) return false;   // Borders slide only along borders.
        for (std::uint32_t t : groupTris[B])
            for (std::uint32_t k : groupsOf(t)) if (k != A && k != B) neighborsB.push_back(k);
        std::sort(neighborsA.begin(), neighborsA.end());
        neighborsA.erase(std::unique(neighborsA.begin(), neighborsA.end()), neighborsA.end());
        std::sort(neighborsB.begin(), neighborsB.end());
        neighborsB.erase(std::unique(neighborsB.begin(), neighborsB.end()), neighborsB.end());
        common.clear();
        std::set_intersection(neighborsA.begin(), neighborsA.end(), neighborsB.begin(),
                              neighborsB.end(), std::back_inserter(common));
        if (common.size() != edgeTris) return false;    // Link condition (manifold).

        const V3 keptPosition = groupPosition[B];
        for (std::uint32_t t : groupTris[A]) {
            const auto g = groupsOf(t);
            if (g[0] == B || g[1] == B || g[2] == B) continue;
            V3 p[3], q[3];
            for (int k = 0; k < 3; ++k) {
                p[k] = groupPosition[g[k]];
                q[k] = g[k] == A ? keptPosition : p[k];
            }
            const V3 n0 = cross(sub(p[1], p[0]), sub(p[2], p[0]));
            const V3 n1 = cross(sub(q[1], q[0]), sub(q[2], q[0]));
            const double l0 = length(n0), l1 = length(n1);
            if (l1 <= 1e-12 * (radius * radius + 1e-30)) return false;  // Degenerates.
            if (dot(n0, n1) <= 1e-3 * l0 * l1) return false;            // Flips.
        }

        // Every live wedge on A needs a connected partner wedge on B.
        for (std::uint32_t t : groupTris[A])
            for (std::uint32_t v : tris[t]) {
                if (group[v] != A) continue;
                if (std::any_of(wedgeMap.begin(), wedgeMap.end(),
                                [v](const auto& m) { return m.first == v; })) continue;
                std::uint32_t partner = std::numeric_limits<std::uint32_t>::max();
                for (std::uint32_t s : groupTris[A]) {
                    const auto& c = tris[s];
                    if (c[0] != v && c[1] != v && c[2] != v) continue;
                    for (std::uint32_t w : c) if (group[w] == B) { partner = w; break; }
                    if (partner != std::numeric_limits<std::uint32_t>::max()) break;
                }
                if (partner == std::numeric_limits<std::uint32_t>::max()) return false;
                wedgeMap.emplace_back(v, partner);
            }

        for (std::uint32_t t : groupTris[A]) {
            const auto g = groupsOf(t);
            if (g[0] == B || g[1] == B || g[2] == B) {
                dead[t] = 1;
                --live;
                continue;
            }
            for (auto& v : tris[t]) {
                if (group[v] != A) continue;
                for (const auto& [from, to] : wedgeMap) if (from == v) { v = to; break; }
            }
            groupTris[B].push_back(t);
        }
        quadric[B].add(quadric[A]);
        metric[B].add(metric[A]);
        alive[A] = 0;
        ++version[B];
        groupTris[A].clear();
        groupTris[A].shrink_to_fit();
        compact(B);
        neighborsB.clear();
        for (std::uint32_t t : groupTris[B])
            for (std::uint32_t k : groupsOf(t)) if (k != B) neighborsB.push_back(k);
        std::sort(neighborsB.begin(), neighborsB.end());
        neighborsB.erase(std::unique(neighborsB.begin(), neighborsB.end()), neighborsB.end());
        for (std::uint32_t n : neighborsB) { push(n, B); push(B, n); }
        return true;
    };

    while (live > target && !heap.empty()) {
        const Candidate c = heap.top();
        heap.pop();
        if (!alive[c.from] || !alive[c.to] || version[c.from] != c.fromVersion ||
            version[c.to] != c.toVersion) continue;
        // Ordering is area-weighted; the cap uses the conservative bound, so a
        // capped candidate is skipped (others may still fit) rather than ending.
        const double bound = boundSq(c.from, c.to);
        if (bound > maxErrorSq) continue;
        if (tryCollapse(c.from, c.to)) acceptedErrorSq = std::max(acceptedErrorSq, bound);
    }

    result.indices.reserve(live * 3);
    for (std::uint32_t t = 0; t < tris.size(); ++t) {
        if (dead[t]) continue;
        result.indices.insert(result.indices.end(), tris[t].begin(), tris[t].end());
    }
    result.triangles = static_cast<std::uint32_t>(result.indices.size() / 3);
    result.relativeError = radius > 0.0 ? static_cast<float>(std::sqrt(acceptedErrorSq) / radius) : 0.0f;
    return result;
}

std::vector<std::uint32_t> compactIndexedVertices(std::span<std::uint32_t> indices,
                                                  std::size_t vertexCount) {
    constexpr std::uint32_t kUnused = std::numeric_limits<std::uint32_t>::max();
    std::vector<std::uint32_t> remap(vertexCount, kUnused);
    std::vector<std::uint32_t> oldOfNew;
    for (auto& index : indices) {
        if (index >= vertexCount)
            throw std::invalid_argument("compactIndexedVertices: index out of range");
        if (remap[index] == kUnused) {
            remap[index] = static_cast<std::uint32_t>(oldOfNew.size());
            oldOfNew.push_back(index);
        }
        index = remap[index];
    }
    return oldOfNew;
}

} // namespace mgfx::scene
