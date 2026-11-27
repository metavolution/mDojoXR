// mgfx/src/scene/usd/USDMeshUploader.cpp — UsdGeomMesh + Cube/Sphere/Cylinder
// → Scene::meshes + Scene::objects + Scene::materials.
//
// ─── MENTAL MODEL ──────────────────────────────────────────────────────────
// Each USD geometry prim becomes:
//   * one Scene::MeshData    (vertices + indices, fully expanded — no per-
//                              face data, no separate normals array; the
//                              renderer's Vertex carries everything)
//   * one Scene::SceneObject (the world transform + mesh/material indices)
//   * one Scene::MaterialDef (via USDMaterialExtractor; falls back to a
//                              displayColor-only material if no PBR binding)
//
// The pxr-side data model is *interleaved-arrays-of-arrays* (separate
// arrays for points / faceVertexCounts / faceVertexIndices / per-corner
// UVs / per-vertex normals…). We flatten each face into a triangle fan,
// resolving every primvar at the right interp granularity, and emit one
// Vertex per triangle corner.
//
// This is the right call because:
//   1. The renderer's Vertex is fixed; a separate "indexed primvars"
//      pipeline isn't worth the complexity for the scenes the engine is
//      asked to render.
//   2. USD authors small per-face overrides (uniform-interp displayColor)
//      that index buffers can't represent without splitting shared verts
//      anyway. Flattening sidesteps the indexing decision.
//   3. The mesh post-load cache (engine-side) deduplicates identical
//      MeshData via content hash, so two cube prims with the same size
//      still share one vk::Mesh after `Engine::adopt`.
//
// Winding: USD authors faceVertexIndices in CCW order by default; if
// `orientation` is "leftHanded" the on-disk order is CW. We always emit
// CCW triangles in the output (matching the engine's CW front-face +
// Y-flip projection — counter-intuitive but P6's coupled rule). The
// leftHanded fix is one swap per triangle.
//
// Primvar interp modes we support (per USD spec):
//   * constant    — one value for the whole prim
//   * uniform     — one value per face
//   * vertex      — one value per point (≡ varying for triangles)
//   * varying     — same as vertex for our purposes
//   * faceVarying — one value per face-corner
//
// We ignore the rare "indexed primvar" optimisation (a smaller value
// array + a separate index array per primvar) — pxr expands this for us
// when we call `ComputeFlattened()`.
// ───────────────────────────────────────────────────────────────────────────

#include "USDInternal.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/gf/vec2f.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/base/tf/token.h>
#include <pxr/base/vt/array.h>
#include <pxr/usd/usdGeom/cube.h>
#include <pxr/usd/usdGeom/cylinder.h>
#include <pxr/usd/usdGeom/mesh.h>
#include <pxr/usd/usdGeom/pointInstancer.h>
#include <pxr/usd/usdGeom/primvarsAPI.h>
#include <pxr/usd/usdGeom/sphere.h>
#include <pxr/usd/usdGeom/tokens.h>
#include <pxr/usd/usdGeom/xformCache.h>
#include <pxr/usd/usd/primRange.h>

#include "mgfx/scene/BoundaryDropLogger.h"

namespace mgfx::scene::usd {

namespace {

constexpr std::string_view kBoundary = "USDMesh";

// ─── World transform for a single prim ───────────────────────────────────
// ComputeLocalToWorldTransform replaces the thread_local UsdGeomXformCache
// allowing safe concurrent access without stage-lifetime issues.
math::mat4 readWorldMat4(const PxrPrim& prim) {
    PXR_NS::UsdGeomImageable img(prim);
    if (!img) return math::mat4(1.0f);
    const PXR_NS::GfMatrix4d M = img.ComputeLocalToWorldTransform(PXR_NS::UsdTimeCode::Default());
    // pxr is row-major; glm is column-major. The transpose-on-load gives
    // us the column-major matrix the engine expects.
    math::mat4 out;
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            out[c][r] = static_cast<float>(M[r][c]);
    return out;
}

// ─── Append a SceneObject for an emitted MeshData ────────────────────────
// Common tail of every extractor. Handles index bookkeeping + name + the
// material resolution dance.
void emitObject(const PxrPrim& prim, Scene& scene, MeshIndex mi,
                 MaterialIndex matIdx, const math::mat4* overrideWorld = nullptr, const std::vector<math::mat4>* instMats = nullptr) {
    SceneObject obj;
    obj.name      = prim.GetPath().GetString();
    obj.transform = overrideWorld ? *overrideWorld : readWorldMat4(prim);
    if (instMats) {
        obj.instanceTransforms = *instMats;
    }
    obj.mesh      = mi;
    obj.material  = matIdx;
    obj.metadata.emplace("usd:primPath", obj.name);
    scene.objects.push_back(std::move(obj));
}

// ─── displayColor / displayOpacity primvar source ────────────────────────
struct DisplayColor {
    enum class Interp : std::uint8_t {
        Constant, Uniform, Vertex, FaceVarying, None
    };
    Interp interp = Interp::None;
    std::vector<PXR_NS::GfVec3f> rgb;
    std::vector<float>           alpha;        // empty ⇒ alpha = 1
    bool hasAuthored = false;
};

DisplayColor::Interp interpFromToken(const PXR_NS::TfToken& t) {
    if (t == PXR_NS::UsdGeomTokens->constant)    return DisplayColor::Interp::Constant;
    if (t == PXR_NS::UsdGeomTokens->uniform)     return DisplayColor::Interp::Uniform;
    if (t == PXR_NS::UsdGeomTokens->vertex)      return DisplayColor::Interp::Vertex;
    if (t == PXR_NS::UsdGeomTokens->varying)     return DisplayColor::Interp::Vertex;  // alias
    if (t == PXR_NS::UsdGeomTokens->faceVarying) return DisplayColor::Interp::FaceVarying;
    return DisplayColor::Interp::None;
}

DisplayColor readDisplayColor(const PXR_NS::UsdGeomGprim& gprim) {
    DisplayColor out;
    PXR_NS::UsdGeomPrimvarsAPI pvAPI(gprim.GetPrim());

    // pxr::UsdGeomPrimvar::ComputeFlattened takes VtArray<T>, not std::vector.
    // We bounce through the VtArray and copy out so the rest of the file can
    // stay pxr-light.
    if (auto pv = gprim.GetDisplayColorPrimvar(); pv && pv.HasAuthoredValue()) {
        out.interp      = interpFromToken(pv.GetInterpolation());
        out.hasAuthored = true;
        PXR_NS::VtArray<PXR_NS::GfVec3f> tmp;
        if (pv.ComputeFlattened(&tmp)) {
            out.rgb.assign(tmp.cbegin(), tmp.cend());
        }
    }
    if (auto pv = gprim.GetDisplayOpacityPrimvar(); pv && pv.HasAuthoredValue()) {
        PXR_NS::VtArray<float> tmp;
        if (pv.ComputeFlattened(&tmp)) {
            out.alpha.assign(tmp.cbegin(), tmp.cend());
        }
    }
    return out;
}

math::vec4 sampleDisplayColor(const DisplayColor& src,
                                std::size_t pointIdx,
                                std::size_t cornerIdx,
                                std::size_t faceIdx) {
    auto pickRgb = [&]() -> PXR_NS::GfVec3f {
        if (src.rgb.empty()) return PXR_NS::GfVec3f(1.0f);
        switch (src.interp) {
            case DisplayColor::Interp::Constant:
                return src.rgb.front();
            case DisplayColor::Interp::Uniform:
                return faceIdx < src.rgb.size() ? src.rgb[faceIdx] : src.rgb.front();
            case DisplayColor::Interp::Vertex:
                return pointIdx < src.rgb.size() ? src.rgb[pointIdx] : src.rgb.front();
            case DisplayColor::Interp::FaceVarying:
                return cornerIdx < src.rgb.size() ? src.rgb[cornerIdx] : src.rgb.front();
            default:
                return PXR_NS::GfVec3f(1.0f);
        }
    };
    const auto rgb = pickRgb();
    float a = 1.0f;
    if (!src.alpha.empty()) {
        switch (src.interp) {
            case DisplayColor::Interp::Constant:    a = src.alpha.front(); break;
            case DisplayColor::Interp::Uniform:     a = faceIdx   < src.alpha.size() ? src.alpha[faceIdx]   : src.alpha.front(); break;
            case DisplayColor::Interp::Vertex:      a = pointIdx  < src.alpha.size() ? src.alpha[pointIdx]  : src.alpha.front(); break;
            case DisplayColor::Interp::FaceVarying: a = cornerIdx < src.alpha.size() ? src.alpha[cornerIdx] : src.alpha.front(); break;
            default: break;
        }
    }
    return math::vec4(rgb[0], rgb[1], rgb[2], a);
}

// ─── Procedural-mesh generators (Cube/Sphere/Cylinder) ───────────────────
// USD primitive shapes need geometry; the loader is CPU-only and can't
// reach into vk::Mesh::makeCube. We generate the same vertex layout
// procedurally here. The resulting MeshData is byte-equivalent to what
// vk::Mesh::makeCube would have produced — both target the canonical
// 96 B Vertex layout.
//
// Mainline's USDMeshUploader uses Mesh::createCube/Sphere/Cylinder from
// the engine; ours stays self-contained so the loader keeps zero Vulkan
// dependency.

void appendCubeGeometry(MeshData& md, float halfExtent) {
    // 24 vertices (4 per face, distinct normals/UVs), 36 indices.
    const float h = halfExtent;
    struct V { math::vec3 p; math::vec3 n; math::vec2 uv; };
    const V faces[6][4] = {
        // +X
        {{{ h,-h,-h},{ 1, 0, 0},{0,0}},{{ h, h,-h},{ 1, 0, 0},{1,0}},
         {{ h, h, h},{ 1, 0, 0},{1,1}},{{ h,-h, h},{ 1, 0, 0},{0,1}}},
        // -X
        {{{-h,-h, h},{-1, 0, 0},{0,0}},{{-h, h, h},{-1, 0, 0},{1,0}},
         {{-h, h,-h},{-1, 0, 0},{1,1}},{{-h,-h,-h},{-1, 0, 0},{0,1}}},
        // +Y
        {{{-h, h,-h},{ 0, 1, 0},{0,0}},{{-h, h, h},{ 0, 1, 0},{1,0}},
         {{ h, h, h},{ 0, 1, 0},{1,1}},{{ h, h,-h},{ 0, 1, 0},{0,1}}},
        // -Y
        {{{-h,-h, h},{ 0,-1, 0},{0,0}},{{-h,-h,-h},{ 0,-1, 0},{1,0}},
         {{ h,-h,-h},{ 0,-1, 0},{1,1}},{{ h,-h, h},{ 0,-1, 0},{0,1}}},
        // +Z
        {{{ h,-h, h},{ 0, 0, 1},{0,0}},{{ h, h, h},{ 0, 0, 1},{1,0}},
         {{-h, h, h},{ 0, 0, 1},{1,1}},{{-h,-h, h},{ 0, 0, 1},{0,1}}},
        // -Z
        {{{-h,-h,-h},{ 0, 0,-1},{0,0}},{{-h, h,-h},{ 0, 0,-1},{1,0}},
         {{ h, h,-h},{ 0, 0,-1},{1,1}},{{ h,-h,-h},{ 0, 0,-1},{0,1}}},
    };
    for (int f = 0; f < 6; ++f) {
        const std::uint32_t base = static_cast<std::uint32_t>(md.vertices.size());
        for (int i = 0; i < 4; ++i) {
            Vertex v{};
            v.position = faces[f][i].p;
            v.normal   = faces[f][i].n;
            v.uv       = faces[f][i].uv;
            md.vertices.push_back(v);
        }
        // Two triangles per face, CCW winding viewed from outside.
        md.indices.insert(md.indices.end(),
            { base + 0, base + 1, base + 2,  base + 0, base + 2, base + 3 });
    }
}

void appendSphereGeometry(MeshData& md, float radius,
                            std::uint32_t meridians, std::uint32_t parallels) {
    // UV sphere — pole-singular UVs are fine for a material-only test.
    // (meridians+1) × (parallels+1) vertices; (meridians × parallels × 2) tris.
    const std::uint32_t base = static_cast<std::uint32_t>(md.vertices.size());
    constexpr float kPi = 3.14159265358979323846f;
    for (std::uint32_t y = 0; y <= parallels; ++y) {
        const float v = float(y) / float(parallels);
        const float lat = (v - 0.5f) * kPi;
        const float cy = std::sin(lat), r = std::cos(lat);
        for (std::uint32_t x = 0; x <= meridians; ++x) {
            const float u = float(x) / float(meridians);
            const float lon = u * 2.0f * kPi;
            const float cx = std::cos(lon), cz = std::sin(lon);
            Vertex vert{};
            vert.position = math::vec3(r * cx * radius, cy * radius, r * cz * radius);
            vert.normal   = math::vec3(r * cx, cy, r * cz);
            vert.uv       = math::vec2(u, 1.0f - v);
            md.vertices.push_back(vert);
        }
    }
    for (std::uint32_t y = 0; y < parallels; ++y) {
        for (std::uint32_t x = 0; x < meridians; ++x) {
            const std::uint32_t i0 = base + y       * (meridians + 1) + x;
            const std::uint32_t i1 = base + (y + 1) * (meridians + 1) + x;
            md.indices.insert(md.indices.end(),
                { i0, i1, i0 + 1,  i0 + 1, i1, i1 + 1 });
        }
    }
}

void appendCylinderGeometry(MeshData& md, float radius, float height,
                              std::uint32_t segs) {
    constexpr float kPi = 3.14159265358979323846f;
    const float halfH = height * 0.5f;
    const std::uint32_t base = static_cast<std::uint32_t>(md.vertices.size());

    // Side ring: (segs+1) verts top + (segs+1) verts bottom.
    for (std::uint32_t i = 0; i <= segs; ++i) {
        const float t = float(i) / float(segs);
        const float a = t * 2.0f * kPi;
        const float cx = std::cos(a), cz = std::sin(a);
        Vertex top{}, bot{};
        top.position = math::vec3(cx * radius,  halfH, cz * radius);
        top.normal   = math::vec3(cx, 0.0f, cz);
        top.uv       = math::vec2(t, 0.0f);
        bot.position = math::vec3(cx * radius, -halfH, cz * radius);
        bot.normal   = top.normal;
        bot.uv       = math::vec2(t, 1.0f);
        md.vertices.push_back(top);
        md.vertices.push_back(bot);
    }
    for (std::uint32_t i = 0; i < segs; ++i) {
        const std::uint32_t a = base + i * 2;
        md.indices.insert(md.indices.end(),
            { a + 0, a + 1, a + 2,  a + 1, a + 3, a + 2 });
    }

    // Caps: centre + ring × 2.
    const std::uint32_t topCentre = static_cast<std::uint32_t>(md.vertices.size());
    Vertex tc{}; tc.position = math::vec3(0.0f, halfH, 0.0f);
    tc.normal = math::vec3(0.0f, 1.0f, 0.0f); tc.uv = math::vec2(0.5f, 0.5f);
    md.vertices.push_back(tc);
    for (std::uint32_t i = 0; i <= segs; ++i) {
        const float t = float(i) / float(segs);
        const float a = t * 2.0f * kPi;
        Vertex v{}; v.position = math::vec3(std::cos(a) * radius, halfH, std::sin(a) * radius);
        v.normal = math::vec3(0.0f, 1.0f, 0.0f);
        v.uv     = math::vec2(0.5f + 0.5f * std::cos(a), 0.5f + 0.5f * std::sin(a));
        md.vertices.push_back(v);
    }
    for (std::uint32_t i = 0; i < segs; ++i) {
        md.indices.insert(md.indices.end(),
            { topCentre, topCentre + 1 + i + 1, topCentre + 1 + i });
    }

    const std::uint32_t botCentre = static_cast<std::uint32_t>(md.vertices.size());
    Vertex bc{}; bc.position = math::vec3(0.0f, -halfH, 0.0f);
    bc.normal = math::vec3(0.0f, -1.0f, 0.0f); bc.uv = math::vec2(0.5f, 0.5f);
    md.vertices.push_back(bc);
    for (std::uint32_t i = 0; i <= segs; ++i) {
        const float t = float(i) / float(segs);
        const float a = t * 2.0f * kPi;
        Vertex v{}; v.position = math::vec3(std::cos(a) * radius, -halfH, std::sin(a) * radius);
        v.normal = math::vec3(0.0f, -1.0f, 0.0f);
        v.uv     = math::vec2(0.5f + 0.5f * std::cos(a), 0.5f - 0.5f * std::sin(a));
        md.vertices.push_back(v);
    }
    for (std::uint32_t i = 0; i < segs; ++i) {
        md.indices.insert(md.indices.end(),
            { botCentre, botCentre + 1 + i, botCentre + 1 + i + 1 });
    }
}

// ─── Compute flat normals when authored normals are missing ──────────────
void computeFlatNormals(MeshData& md) {
    // Iterate triangles; assign each vertex its containing triangle's
    // face normal. With our flatten-to-triangles approach, each vertex
    // belongs to exactly one triangle, so there's no smooth-vs-flat
    // ambiguity.
    for (std::size_t i = 0; i + 2 < md.indices.size(); i += 3) {
        const auto i0 = md.indices[i + 0];
        const auto i1 = md.indices[i + 1];
        const auto i2 = md.indices[i + 2];
        const math::vec3 e1 = md.vertices[i1].position - md.vertices[i0].position;
        const math::vec3 e2 = md.vertices[i2].position - md.vertices[i0].position;
        const math::vec3 n  = glm::cross(e1, e2);
        const float len2 = n.x * n.x + n.y * n.y + n.z * n.z;
        const math::vec3 nn = (len2 > 0.0f)
            ? n * (1.0f / std::sqrt(len2))
            : math::vec3(0.0f, 1.0f, 0.0f);
        md.vertices[i0].normal = nn;
        md.vertices[i1].normal = nn;
        md.vertices[i2].normal = nn;
    }
}

}  // anonymous namespace

// ─────────────────────────────────────────────────────────────────────────
// extractMesh — UsdGeomMesh → MeshData (full primvar-aware extraction)
// ─────────────────────────────────────────────────────────────────────────
bool extractMesh(const PxrPrim& prim, Scene& outScene,
                  AssetCapabilityReport& caps, std::mutex& outMutex, const math::mat4* overrideWorld, const std::vector<math::mat4>* instMats) {
    const PXR_NS::UsdGeomMesh meshSchema(prim);
    if (!meshSchema) return false;

    // ─── Required attrs ────────────────────────────────────────────────
    PXR_NS::VtArray<PXR_NS::GfVec3f>   points;
    PXR_NS::VtArray<int>               faceVertCounts;
    PXR_NS::VtArray<int>               faceVertIndices;
    if (!meshSchema.GetPointsAttr().Get(&points) || points.empty()) {
        MGFX_REPORT_BOUNDARY_DROP(
            kBoundary, "points",
            std::string(prim.GetPath().GetString()),
            std::string(prim.GetPath().GetString()),
            "UsdGeomMesh has no authored points — skipped");
        return false;
    }
    meshSchema.GetFaceVertexCountsAttr().Get(&faceVertCounts);
    meshSchema.GetFaceVertexIndicesAttr().Get(&faceVertIndices);
    if (faceVertCounts.empty() || faceVertIndices.empty()) {
        MGFX_REPORT_BOUNDARY_DROP(
            kBoundary, "faces",
            std::string(prim.GetPath().GetString()),
            std::string(prim.GetPath().GetString()),
            "UsdGeomMesh has no faces — skipped");
        return false;
    }

    // Orientation: leftHanded ⇒ swap winding; everything else is CCW.
    PXR_NS::TfToken orientation = PXR_NS::UsdGeomTokens->rightHanded;
    meshSchema.GetOrientationAttr().Get(&orientation);
    const bool leftHanded = (orientation == PXR_NS::UsdGeomTokens->leftHanded);

    // ─── Optional primvars ────────────────────────────────────────────
    PXR_NS::VtArray<PXR_NS::GfVec3f> normals;
    PXR_NS::TfToken normalsInterp = PXR_NS::UsdGeomTokens->vertex;
    {
        auto attr = meshSchema.GetNormalsAttr();
        if (attr.HasAuthoredValue()) {
            attr.Get(&normals);
            // Normals authored at the schema level use `interpolation`
            // metadata on the attr itself.
            attr.GetMetadata(PXR_NS::TfToken("interpolation"), &normalsInterp);
        }
    }

    PXR_NS::VtArray<PXR_NS::GfVec2f> uvs;
    PXR_NS::TfToken uvsInterp = PXR_NS::UsdGeomTokens->vertex;
    {
        PXR_NS::UsdGeomPrimvarsAPI pvAPI(prim);
        auto stPv = pvAPI.GetPrimvar(PXR_NS::TfToken("st"));
        if (!stPv) stPv = pvAPI.GetPrimvar(PXR_NS::TfToken("UVMap"));
        if (stPv && stPv.HasAuthoredValue()) {
            stPv.ComputeFlattened(&uvs);
            uvsInterp = stPv.GetInterpolation();
        }
    }

    const DisplayColor displayColor = readDisplayColor(meshSchema);

    // ─── Triangulate (fan per face), emit one Vertex per corner ────────
    MeshData md;
    md.name = prim.GetPath().GetString();

    // Reserve a reasonable capacity — most authored faces are quads, so
    // estimate 6 indices per quad (2 triangles).
    md.vertices.reserve(faceVertIndices.size());
    md.indices.reserve(faceVertCounts.size() * 6);

    std::size_t cornerCursor = 0;   // running offset into faceVertIndices
    bool sawNormals = !normals.empty();
    bool sawUVs     = !uvs.empty();

    for (std::size_t f = 0; f < faceVertCounts.size(); ++f) {
        const int nFaceVerts = faceVertCounts[f];
        if (nFaceVerts < 3) { cornerCursor += static_cast<std::size_t>(nFaceVerts); continue; }

        // Emit n-2 triangles per n-gon (fan from first corner).
        const std::size_t base = md.vertices.size();
        for (int c = 0; c < nFaceVerts; ++c) {
            const std::size_t cornerIdx = cornerCursor + static_cast<std::size_t>(c);
            const int pointIdxI = faceVertIndices[cornerIdx];
            if (pointIdxI < 0 || static_cast<std::size_t>(pointIdxI) >= points.size()) {
                // Bad index — skip this face entirely.
                md.vertices.resize(base);
                cornerCursor += static_cast<std::size_t>(nFaceVerts);
                goto nextFace;
            }
            const std::size_t pointIdx = static_cast<std::size_t>(pointIdxI);
            Vertex v{};
            v.position = math::vec3(points[pointIdx][0], points[pointIdx][1], points[pointIdx][2]);

            // Normals
            if (sawNormals) {
                const PXR_NS::GfVec3f* n = nullptr;
                if (normalsInterp == PXR_NS::UsdGeomTokens->faceVarying) {
                    if (cornerIdx < normals.size()) n = &normals[cornerIdx];
                } else if (normalsInterp == PXR_NS::UsdGeomTokens->uniform) {
                    if (f < normals.size()) n = &normals[f];
                } else {
                    // vertex / varying / unspecified
                    if (pointIdx < normals.size()) n = &normals[pointIdx];
                }
                v.normal = n ? math::vec3((*n)[0], (*n)[1], (*n)[2]) : math::vec3(0.0f, 1.0f, 0.0f);
            } else {
                v.normal = math::vec3(0.0f, 1.0f, 0.0f);  // placeholder — recomputed below
            }

            // UVs
            if (sawUVs) {
                const PXR_NS::GfVec2f* uv = nullptr;
                if (uvsInterp == PXR_NS::UsdGeomTokens->faceVarying) {
                    if (cornerIdx < uvs.size()) uv = &uvs[cornerIdx];
                } else if (uvsInterp == PXR_NS::UsdGeomTokens->uniform) {
                    if (f < uvs.size()) uv = &uvs[f];
                } else {
                    if (pointIdx < uvs.size()) uv = &uvs[pointIdx];
                }
                v.uv = uv ? math::vec2((*uv)[0], (*uv)[1]) : math::vec2(0.0f);
            }

            // displayColor (vertex-color path)
            if (displayColor.hasAuthored) {
                v.color = sampleDisplayColor(displayColor, pointIdx, cornerIdx, f);
            }

            md.vertices.push_back(v);
        }

        // Fan from base into n-2 triangles. Fix winding for leftHanded.
        for (int c = 1; c + 1 < nFaceVerts; ++c) {
            const std::uint32_t i0 = static_cast<std::uint32_t>(base);
            const std::uint32_t i1 = static_cast<std::uint32_t>(base + c);
            const std::uint32_t i2 = static_cast<std::uint32_t>(base + c + 1);
            if (leftHanded) {
                md.indices.push_back(i0);
                md.indices.push_back(i2);
                md.indices.push_back(i1);
            } else {
                md.indices.push_back(i0);
                md.indices.push_back(i1);
                md.indices.push_back(i2);
            }
        }
        cornerCursor += static_cast<std::size_t>(nFaceVerts);
        nextFace: ;
    }

    if (md.indices.empty()) return false;

    if (!sawNormals) computeFlatNormals(md);

    // Material — try PBR (UsdPreviewSurface) first; fall back to default.
    MaterialIndex matIdx = extractMaterial(prim, outScene, caps, outMutex);

    std::scoped_lock lock(outMutex);
    
    caps.hasIndexedMeshes = true;
    if (sawNormals)              caps.hasVertexNormals = true;
    if (sawUVs)                  caps.hasVertexUVs     = true;
    if (displayColor.hasAuthored) caps.hasVertexColors = true;

    if (matIdx == kInvalidIndex) {
        // Fall back to a default white-dielectric material so the object
        // still renders. The displayColor primvar already lives in the
        // vertex stream and modulates baseColor in mesh.frag.
        MaterialDef defaultMat;
        defaultMat.name         = std::string(prim.GetPath().GetString()) + "/<default>";
        defaultMat.sourceFormat = "USD";
        matIdx = static_cast<MaterialIndex>(outScene.materials.size());
        outScene.materials.push_back(std::move(defaultMat));
    }

    const MeshIndex mi = static_cast<MeshIndex>(outScene.meshes.size());
    outScene.meshes.push_back(std::move(md));
    emitObject(prim, outScene, mi, matIdx, overrideWorld, instMats);
    return true;
}

// ─────────────────────────────────────────────────────────────────────────
// extractCube — UsdGeomCube → MeshData (procedural cube of `size` extent)
// ─────────────────────────────────────────────────────────────────────────
bool extractCube(const PxrPrim& prim, Scene& outScene, AssetCapabilityReport& caps, std::mutex& outMutex, const math::mat4* overrideWorld, const std::vector<math::mat4>* instMats) {
    const PXR_NS::UsdGeomCube cubeSchema(prim);
    if (!cubeSchema) return false;

    double size = 2.0;
    cubeSchema.GetSizeAttr().Get(&size);

    MeshData md;
    md.name = prim.GetPath().GetString();
    appendCubeGeometry(md, static_cast<float>(size * 0.5));

    MaterialIndex matIdx = extractMaterial(prim, outScene, caps, outMutex);

    std::scoped_lock lock(outMutex);
    
    caps.hasIndexedMeshes = true;
    caps.hasVertexNormals = true;
    caps.hasVertexUVs     = true;

    if (matIdx == kInvalidIndex) {
        MaterialDef m; m.name = md.name + "/<default>"; m.sourceFormat = "USD";
        matIdx = static_cast<MaterialIndex>(outScene.materials.size());
        outScene.materials.push_back(std::move(m));
    }

    const MeshIndex mi = static_cast<MeshIndex>(outScene.meshes.size());
    outScene.meshes.push_back(std::move(md));
    emitObject(prim, outScene, mi, matIdx, overrideWorld, instMats);
    return true;
}

// ─────────────────────────────────────────────────────────────────────────
bool extractSphere(const PxrPrim& prim, Scene& outScene, AssetCapabilityReport& caps, std::mutex& outMutex, const math::mat4* overrideWorld, const std::vector<math::mat4>* instMats) {
    const PXR_NS::UsdGeomSphere sphereSchema(prim);
    if (!sphereSchema) return false;

    double radius = 1.0;
    sphereSchema.GetRadiusAttr().Get(&radius);

    MeshData md;
    md.name = prim.GetPath().GetString();
    appendSphereGeometry(md, static_cast<float>(radius), 32, 16);

    MaterialIndex matIdx = extractMaterial(prim, outScene, caps, outMutex);

    std::scoped_lock lock(outMutex);
    
    caps.hasIndexedMeshes = true;
    caps.hasVertexNormals = true;
    caps.hasVertexUVs     = true;

    if (matIdx == kInvalidIndex) {
        MaterialDef m; m.name = md.name + "/<default>"; m.sourceFormat = "USD";
        matIdx = static_cast<MaterialIndex>(outScene.materials.size());
        outScene.materials.push_back(std::move(m));
    }

    const MeshIndex mi = static_cast<MeshIndex>(outScene.meshes.size());
    outScene.meshes.push_back(std::move(md));
    emitObject(prim, outScene, mi, matIdx, overrideWorld, instMats);
    return true;
}

// ─────────────────────────────────────────────────────────────────────────
bool extractCylinder(const PxrPrim& prim, Scene& outScene, AssetCapabilityReport& caps, std::mutex& outMutex, const math::mat4* overrideWorld, const std::vector<math::mat4>* instMats) {
    const PXR_NS::UsdGeomCylinder cylSchema(prim);
    if (!cylSchema) return false;

    double radius = 1.0, height = 2.0;
    cylSchema.GetRadiusAttr().Get(&radius);
    cylSchema.GetHeightAttr().Get(&height);

    MeshData md;
    md.name = prim.GetPath().GetString();
    appendCylinderGeometry(md, static_cast<float>(radius), static_cast<float>(height), 32);

    MaterialIndex matIdx = extractMaterial(prim, outScene, caps, outMutex);

    std::scoped_lock lock(outMutex);

    caps.hasIndexedMeshes = true;
    caps.hasVertexNormals = true;
    caps.hasVertexUVs     = true;

    if (matIdx == kInvalidIndex) {
        MaterialDef m; m.name = md.name + "/<default>"; m.sourceFormat = "USD";
        matIdx = static_cast<MaterialIndex>(outScene.materials.size());
        outScene.materials.push_back(std::move(m));
    }

    const MeshIndex mi = static_cast<MeshIndex>(outScene.meshes.size());
    outScene.meshes.push_back(std::move(md));
    emitObject(prim, outScene, mi, matIdx, overrideWorld, instMats);
    return true;
}

// ─────────────────────────────────────────────────────────────────────────
// extractPointInstancer — UsdGeomPointInstancer → Evaluates and extracts prototypes
// ─────────────────────────────────────────────────────────────────────────
bool extractPointInstancer(const PxrPrim& prim, Scene& outScene, AssetCapabilityReport& caps, std::mutex& outMutex) {
    PXR_NS::UsdGeomPointInstancer instancer(prim);
    if (!instancer) return false;

    PXR_NS::VtArray<int> protoIndices;
    if (!instancer.GetProtoIndicesAttr().Get(&protoIndices)) return false;

    PXR_NS::SdfPathVector protoPaths;
    instancer.GetPrototypesRel().GetTargets(&protoPaths);
    if (protoPaths.empty()) return false;

    PXR_NS::VtArray<PXR_NS::GfMatrix4d> xforms;
    if (!instancer.ComputeInstanceTransformsAtTime(&xforms, PXR_NS::UsdTimeCode::Default(), PXR_NS::UsdTimeCode::Default())) return false;

    std::vector<std::vector<math::mat4>> protoInstanceMats(protoPaths.size());
    for (size_t i = 0; i < protoIndices.size(); ++i) {
        int p = protoIndices[i];
        if (p >= 0 && static_cast<size_t>(p) < protoPaths.size() && i < xforms.size()) {
            math::mat4 M;
            for(int r=0; r<4; ++r) for(int c=0; c<4; ++c) M[c][r] = static_cast<float>(xforms[i][r][c]);
            protoInstanceMats[static_cast<size_t>(p)].push_back(M);
        }
    }

    math::mat4 instancerWorld = readWorldMat4(prim);
    bool ok = false;

    for (size_t p = 0; p < protoPaths.size(); ++p) {
        if (protoInstanceMats[p].empty()) continue;
        PxrPrim protoPrim = prim.GetStage()->GetPrimAtPath(protoPaths[p]);
        if (!protoPrim) continue;
        
        math::mat4 protoRootWorld = readWorldMat4(protoPrim);
        math::mat4 invProtoRootWorld = glm::inverse(protoRootWorld);

        for (const PxrPrim& child : PXR_NS::UsdPrimRange(protoPrim)) {
            if (!child || !child.IsActive()) continue;
            
            bool isMesh = child.IsA<PXR_NS::UsdGeomMesh>();
            bool isCube = child.IsA<PXR_NS::UsdGeomCube>();
            bool isSphere = child.IsA<PXR_NS::UsdGeomSphere>();
            bool isCyl = child.IsA<PXR_NS::UsdGeomCylinder>();

            if (isMesh || isCube || isSphere || isCyl) {
                math::mat4 childWorld = readWorldMat4(child);
                math::mat4 localToProtoRoot = invProtoRootWorld * childWorld;
                
                std::vector<math::mat4> finalInstMats;
                finalInstMats.reserve(protoInstanceMats[p].size());
                for (const auto& m : protoInstanceMats[p]) {
                    finalInstMats.push_back(m * localToProtoRoot);
                }

                if (isMesh) ok |= extractMesh(child, outScene, caps, outMutex, &instancerWorld, &finalInstMats);
                else if (isCube) ok |= extractCube(child, outScene, caps, outMutex, &instancerWorld, &finalInstMats);
                else if (isSphere) ok |= extractSphere(child, outScene, caps, outMutex, &instancerWorld, &finalInstMats);
                else if (isCyl) ok |= extractCylinder(child, outScene, caps, outMutex, &instancerWorld, &finalInstMats);
            }
        }
    }
    
    if (ok) {
        std::scoped_lock lock(outMutex);
        caps.hasGpuInstancing = true;
    }
    return ok;
}

}  // namespace mgfx::scene::usd
