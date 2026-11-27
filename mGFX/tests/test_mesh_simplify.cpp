// CPU contract test: QEM simplifier, vertex compaction, screen-height LOD
// selection and error-derived transitions. No Vulkan device required.
#include "mgfx/scene/MeshLodSelection.h"
#include "mgfx/scene/MeshSimplify.h"

#include <glm/gtc/matrix_transform.hpp>

#include <array>
#include <cmath>
#include <cstdio>
#include <map>
#include <stdexcept>
#include <vector>

namespace {
struct P { float x, y, z, u, v; }; // Position first; extra floats emulate a wider vertex.

void check(bool ok, const char* why) {
    if (!ok) throw std::runtime_error(why);
}

// UV sphere with a duplicated u-seam column and per-segment pole wedges.
void makeSphere(int seg, int rings, std::vector<P>& v, std::vector<std::uint32_t>& idx) {
    for (int r = 0; r <= rings; ++r)
        for (int s = 0; s <= seg; ++s) {
            const float th = 3.14159265f * float(r) / float(rings);
            const float ph = 2.0f * 3.14159265f * float(s % seg) / float(seg);
            const bool pole = r == 0 || r == rings; // Exact pole wedges (sin(pi) != 0 in float).
            const float ring = pole ? 0.0f : std::sin(th);
            v.push_back({ring * std::cos(ph), r == 0 ? 1.0f : (r == rings ? -1.0f : std::cos(th)),
                         ring * std::sin(ph), float(s) / float(seg), float(r) / float(rings)});
        }
    for (int r = 0; r < rings; ++r)
        for (int s = 0; s < seg; ++s) {
            const auto a = std::uint32_t(r * (seg + 1) + s), b = a + 1;
            const auto c = a + std::uint32_t(seg + 1), d = c + 1;
            idx.insert(idx.end(), {a, b, c, b, d, c});
        }
}

void makeGrid(int n, std::vector<P>& v, std::vector<std::uint32_t>& idx) {
    for (int y = 0; y <= n; ++y)
        for (int x = 0; x <= n; ++x) v.push_back({float(x), 0.0f, float(y), 0, 0});
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) {
            const auto a = std::uint32_t(y * (n + 1) + x), b = a + 1;
            const auto c = a + std::uint32_t(n + 1), d = c + 1;
            idx.insert(idx.end(), {a, c, b, b, c, d});
        }
}

// Position-space open edges (a watertight surface has none).
std::size_t openEdges(const std::vector<P>& v, const std::vector<std::uint32_t>& idx) {
    std::map<std::array<float, 3>, int> id;
    auto key = [&](std::uint32_t i) {
        const std::array<float, 3> k{v[i].x == 0 ? 0.0f : v[i].x, v[i].y == 0 ? 0.0f : v[i].y,
                                     v[i].z == 0 ? 0.0f : v[i].z};
        return id.try_emplace(k, int(id.size())).first->second;
    };
    std::map<std::pair<int, int>, int> uses;
    for (std::size_t i = 0; i < idx.size(); i += 3) {
        const int k[3]{key(idx[i]), key(idx[i + 1]), key(idx[i + 2])};
        if (k[0] == k[1] || k[1] == k[2] || k[0] == k[2]) continue; // Degenerate pole caps.
        for (int e = 0; e < 3; ++e) {
            int a = k[e], b = k[(e + 1) % 3];
            if (a > b) std::swap(a, b);
            ++uses[{a, b}];
        }
    }
    std::size_t open = 0;
    for (const auto& [edge, n] : uses) open += n == 1;
    return open;
}
} // namespace

int main() try {
    using namespace mgfx;
    // ── Sphere: seams preserved, orientation kept, error bounded ──
    std::vector<P> sv; std::vector<std::uint32_t> si;
    makeSphere(64, 32, sv, si);
    check(openEdges(sv, si) == 0, "source sphere must be watertight in position space");
    scene::MeshSimplifyOptions opt; opt.targetTriangleRatio = 0.25f; opt.maxRelativeError = 0.1f;
    const auto quarter = scene::simplifyMeshIndices(&sv[0].x, sv.size(), sizeof(P), si, opt);
    std::printf("sphere: %u -> %u triangles, relative error %.4f\n", quarter.sourceTriangles,
                quarter.triangles, double(quarter.relativeError));
    check(quarter.triangles <= quarter.sourceTriangles * 30 / 100, "sphere must reach ~25%");
    check(quarter.relativeError > 0.0f && quarter.relativeError < 0.1f, "error within cap");
    check(openEdges(sv, quarter.indices) == 0, "seams/poles must not tear");
    const auto facing = [&](const std::vector<std::uint32_t>& idx, std::size_t i) {
        const P& a = sv[idx[i]]; const P& b = sv[idx[i + 1]]; const P& c = sv[idx[i + 2]];
        const glm::vec3 n = glm::cross(glm::vec3(b.x - a.x, b.y - a.y, b.z - a.z),
                                       glm::vec3(c.x - a.x, c.y - a.y, c.z - a.z));
        const glm::vec3 centroid((a.x + b.x + c.x) / 3, (a.y + b.y + c.y) / 3, (a.z + b.z + c.z) / 3);
        return std::pair{glm::length(n), glm::dot(n, centroid)};
    };
    int sourceSign = 0;
    for (std::size_t i = 0; i < si.size(); i += 3)
        if (const auto [len, d] = facing(si, i); len > 0.0f) sourceSign += d > 0.0f ? 1 : -1;
    check(sourceSign != 0, "source orientation");
    for (std::size_t i = 0; i < quarter.indices.size(); i += 3) {
        const auto [len, d] = facing(quarter.indices, i);
        check(len > 0.0f, "no degenerate output triangles");
        check((d > 0.0f) == (sourceSign > 0), "winding preserved");
    }
    opt.maxRelativeError = 0.0f;
    const auto capped = scene::simplifyMeshIndices(&sv[0].x, sv.size(), sizeof(P), si, opt);
    check(capped.triangles * 10 > capped.sourceTriangles * 9, "zero error cap keeps curved surface");

    // ── Flat grid: coplanar collapse is free; borders lock or slide ──
    std::vector<P> gv; std::vector<std::uint32_t> gi;
    makeGrid(32, gv, gi);
    scene::MeshSimplifyOptions flat; flat.targetTriangleRatio = 0.05f; flat.maxRelativeError = 0.001f;
    const auto slid = scene::simplifyMeshIndices(&gv[0].x, gv.size(), sizeof(P), gi, flat);
    std::printf("grid: %u -> %u triangles (sliding borders)\n", slid.sourceTriangles, slid.triangles);
    check(slid.triangles <= slid.sourceTriangles / 10, "planar grid must collapse heavily");
    flat.lockBorders = true;
    const auto lockedGrid = scene::simplifyMeshIndices(&gv[0].x, gv.size(), sizeof(P), gi, flat);
    std::vector<bool> used(gv.size(), false);
    for (auto i : lockedGrid.indices) used[i] = true;
    for (std::size_t i = 0; i < gv.size(); ++i) {
        const bool onBorder = gv[i].x == 0 || gv[i].z == 0 || gv[i].x == 32 || gv[i].z == 32;
        if (onBorder) check(used[i], "locked border vertex must survive");
    }
    check(lockedGrid.triangles < lockedGrid.sourceTriangles / 3, "locked grid still reduces interior");

    // ── Compaction ──
    std::vector<std::uint32_t> compactIdx = quarter.indices;
    const auto oldOfNew = scene::compactIndexedVertices(compactIdx, sv.size());
    check(oldOfNew.size() < sv.size(), "compaction drops unused vertices");
    for (std::size_t i = 0; i < compactIdx.size(); ++i)
        check(oldOfNew[compactIdx[i]] == quarter.indices[i], "compaction remap exact");

    // ── Invalid input ──
    bool threw = false;
    try { const std::vector<std::uint32_t> bad{0, 1}; (void)scene::simplifyMeshIndices(&sv[0].x, sv.size(), sizeof(P), bad, opt); }
    catch (const std::invalid_argument&) { threw = true; }
    check(threw, "non-triangle list must throw");
    threw = false;
    try { const std::vector<std::uint32_t> bad{0, 1, 999999}; (void)scene::simplifyMeshIndices(&sv[0].x, sv.size(), sizeof(P), bad, opt); }
    catch (const std::invalid_argument&) { threw = true; }
    check(threw, "out-of-range index must throw");

    // Empty index lists are valid, but no index can refer to an empty vertex set.
    const auto emptyMesh = scene::simplifyMeshIndices(nullptr, 0, 0, {}, opt);
    check(emptyMesh.indices.empty() && emptyMesh.sourceTriangles == 0 &&
          emptyMesh.triangles == 0 && emptyMesh.relativeError == 0.0f,
          "empty mesh must produce an empty result");
    const auto noTriangles = scene::simplifyMeshIndices(&sv[0].x, sv.size(), sizeof(P), {}, opt);
    check(noTriangles.indices.empty() && noTriangles.sourceTriangles == 0 &&
          noTriangles.triangles == 0 && noTriangles.relativeError == 0.0f,
          "vertices without indices must produce an empty result");
    const std::array<std::uint32_t, 3> oneTriangle{0, 0, 0};
    const std::array<std::uint32_t, 6> twoTriangles{0, 0, 0, 1, 2, 3};
    for (const auto bad : {std::span<const std::uint32_t>(oneTriangle),
                           std::span<const std::uint32_t>(twoTriangles)}) {
        threw = false;
        try { (void)scene::simplifyMeshIndices(nullptr, 0, 0, bad, opt); }
        catch (const std::invalid_argument&) { threw = true; }
        check(threw, "indices without vertices must throw");
    }

    // ── Screen-relative-height selection ──
    const std::array<float, 2> heights{0.5f, 0.25f};
    scene::MeshLodScreenPolicy screen{heights, 0.1f, 1.0f};
    check(scene::validMeshLodScreenPolicy(screen), "valid screen policy rejected");
    const math::BoundingSphere unit{math::vec3(0.0f), 1.0f};
    FrameViews family{};
    auto eye = [&](std::size_t i, float x, float z) {
        auto& view = family.views[i];
        view.eye = math::vec3(x, 0, z);
        view.view = glm::lookAt(view.eye, math::vec3(x, 0, 0), math::vec3(0, 1, 0));
        view.unjitteredProjection = glm::perspective(glm::radians(60.0f), 1.0f, 0.1f, 100.0f);
        view.unjitteredProjection[1][1] *= -1.0f; // Vulkan Y flip must not matter.
        view.nearPlane = 0.1f;
    };
    family.count = 1;
    eye(0, 0, 2);  check(scene::selectMeshLodByScreenHeight(screen, unit, family) == 0, "h=1.0 fine");
    eye(0, 0, 5);  check(scene::selectMeshLodByScreenHeight(screen, unit, family) == 1, "h=0.354 mid");
    eye(0, 0, 10); check(scene::selectMeshLodByScreenHeight(screen, unit, family) == 2, "h=0.174 coarse");
    screen.lodBias = 2.0f;
    eye(0, 0, 5);  check(scene::selectMeshLodByScreenHeight(screen, unit, family) == 0, "lodBias keeps detail");
    screen.lodBias = 1.0f;
    eye(0, 0, 3.7f); // h = 0.486: raw 1, inside the coarsening band [0.45, 0.5).
    check(scene::selectMeshLodByScreenHeight(screen, unit, family) == 1, "coarsen case needs raw middle level");
    check(scene::selectMeshLodByScreenHeight(screen, unit, family, 0) == 0, "coarsen hysteresis");
    eye(0, 0, 4.1f); // h = 0.436: crosses the 0.45 coarsening boundary.
    check(scene::selectMeshLodByScreenHeight(screen, unit, family, 0) == 1, "coarsen past band");
    eye(0, 0, 3.4f); // h = 0.533: raw 0, inside the refinement band [0.5, 0.55).
    check(scene::selectMeshLodByScreenHeight(screen, unit, family) == 0, "refine case needs raw fine level");
    check(scene::selectMeshLodByScreenHeight(screen, unit, family, 1) == 1, "refine hysteresis");
    eye(0, 0, 3.3f); // h = 0.551: crosses the 0.55 refinement boundary.
    check(scene::selectMeshLodByScreenHeight(screen, unit, family, 1) == 0, "exact projected height crosses refine band");
    eye(0, 0, 3.0f);
    check(scene::selectMeshLodByScreenHeight(screen, unit, family, 1) == 0, "refine past band");
    family.count = 2; eye(0, 0, 10); eye(1, 0.06f, 2);
    check(scene::selectMeshLodByScreenHeight(screen, unit, family) == 0, "finest eye wins");
    family.count = 1; eye(0, 0, 1.05f);
    check(scene::selectMeshLodByScreenHeight(screen, unit, family, 2) == 0, "near plane -> fine");
    const std::array<float, 2> ascending{0.25f, 0.5f};
    check(!scene::validMeshLodScreenPolicy({ascending, 0.1f, 1.0f}), "ascending heights invalid");
    check(!scene::validMeshLodScreenPolicy({heights, 0.1f, 0.0f}), "zero bias invalid");

    // ── Error-derived transitions ──
    const std::array<float, 3> errors{0.01f, 0.04f, 0.04f};
    const auto derived = scene::screenHeightsForPixelError(errors, 1.0f, 1000.0f);
    check(derived.size() == 3, "three transitions");
    check(std::abs(derived[0] - 0.2f) < 1e-5f && std::abs(derived[1] - 0.05f) < 1e-5f, "h = 2px/(eH)");
    check(derived[2] < derived[1], "equal errors still strictly descending");
    check(scene::validMeshLodScreenPolicy({derived, 0.1f, 1.0f}), "derived policy valid");
    std::puts("test_mesh_simplify: ok");
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "test_mesh_simplify FAILED: %s\n", e.what());
    return 1;
}
