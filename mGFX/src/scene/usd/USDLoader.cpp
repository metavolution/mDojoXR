// mgfx/src/scene/usd/USDLoader.cpp — see header for design.
//
// ─── FILE ORGANISATION ────────────────────────────────────────────────────
// 1. pxr includes (heavyweight; one TU per slice — see USDInternal.h)
// 2. Anonymous-namespace helpers: stage-axis read, header-sniff probes,
//    per-prim try/catch wrapper, displayColor → vertex-color path
// 3. USDLoader interface methods.
// ───────────────────────────────────────────────────────────────────────────

#include "mgfx/scene/usd/USDLoader.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <stdexcept>
#include <string>
#include <vector>
#include <mutex>
#include <atomic>
#include <execution>

#include <pxr/pxr.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/primRange.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/cube.h>
#include <pxr/usd/usdGeom/cylinder.h>
#include <pxr/usd/usdGeom/imageable.h>
#include <pxr/usd/usdGeom/mesh.h>
#include <pxr/usd/usdGeom/metrics.h>
#include <pxr/usd/usdGeom/pointInstancer.h>
#include <pxr/usd/usdGeom/sphere.h>
#include <pxr/usd/usdGeom/xformCache.h>
#include <pxr/usd/usdLux/lightAPI.h>

#include "mgfx/scene/BoundaryDropLogger.h"
#include "USDInternal.h"

namespace mgfx::scene::usd {

namespace {

constexpr std::string_view kBoundary = "USDLoad";

// Recognised USD extensions. Order doesn't matter — UniversalAssetLoader
// only iterates.
inline constexpr std::array<std::string_view, 4> kExts = {
    ".usd", ".usda", ".usdc", ".usdz",
};

// Try `f()` inside a try/catch that swallows any pxr exception and logs
// it as a boundary drop. The whole point is "one bad prim doesn't kill
// the stage" — mainline calls this fault isolation; we do the same.
//
// `outThrew` is bumped on any caught exception so the caller can split
// "n prims skipped (exception)" from "n prims skipped (clean reason)" in
// its summary diagnostic — the operator needs that distinction to tell a
// healthy load apart from a stage where something is fundamentally broken.
template <class F>
bool tryPerPrim(const PxrPrim& prim, std::string_view stage, F&& f,
                  std::size_t* outThrew = nullptr) {
    try {
        return f();
    } catch (const std::exception& e) {
        if (outThrew) ++*outThrew;
        MGFX_REPORT_BOUNDARY_DROP(
            kBoundary, "prim",
            std::string(prim.GetPath().GetString()),
            std::string("stage=") + std::string(stage) + ", what=" + e.what(),
            "pxr threw during prim handling — prim skipped");
        return false;
    } catch (...) {
        if (outThrew) ++*outThrew;
        MGFX_REPORT_BOUNDARY_DROP(
            kBoundary, "prim",
            std::string(prim.GetPath().GetString()),
            std::string("stage=") + std::string(stage),
            "pxr threw unknown exception during prim handling — prim skipped");
        return false;
    }
}

// Stage-axis + units → SceneObject world transform. USD authors per-stage
// `upAxis` ("Y" or "Z") and `metersPerUnit`. Our renderer is Y-up,
// metres-per-unit = 1. We capture both onto Scene::metadata so a future
// "respect upAxis" pass can read them, but we don't auto-rotate today —
// the docu's existing assets are predominantly Y-up.
void captureStageMetadata(const PxrStageRefPtr& stage, Scene& s) {
    const PXR_NS::TfToken upAxis = PXR_NS::UsdGeomGetStageUpAxis(stage);
    s.metadata.emplace("usd:upAxis", upAxis.GetString());

    const double mpu = PXR_NS::UsdGeomGetStageMetersPerUnit(stage);
    s.metadata.emplace("usd:metersPerUnit", std::to_string(mpu));

    if (auto root = stage->GetDefaultPrim()) {
        s.metadata.emplace("usd:defaultPrim", root.GetPath().GetString());
    }
}

}  // anonymous namespace

// ─────────────────────────────────────────────────────────────────────────
// USDLoader interface
// ─────────────────────────────────────────────────────────────────────────

USDLoader::USDLoader()  = default;
USDLoader::~USDLoader() = default;

std::span<const std::string_view> USDLoader::extensions() const noexcept {
    return std::span<const std::string_view>(kExts.data(), kExts.size());
}

bool USDLoader::canHandle(const AssetHeaderView& h) const noexcept {
    // Magic-byte probes first — most reliable.
    if (h.startsWith("PXR-USDC")) return true;          // binary USD
    if (h.startsWith("#usda"))    return true;          // ASCII USD

    // USDZ is a zip; the canonical zip magic is "PK\x03\x04". Even the
    // most permissive zip writers (pxr's own UsdZipFileWriter included)
    // emit it as the first 4 bytes.
    if (h.startsWith("PK\x03\x04") && h.extensionIs(".usdz")) return true;

    // Extension-only fallbacks: the .usd extension is ambiguous between
    // ASCII/binary; pxr decides on Open(). The other extensions resolved
    // via magic above. .usda + .usdc may have BOM/whitespace ahead of the
    // documented magic in pathological files; trust the extension as a
    // last resort.
    for (auto ext : kExts) if (h.extensionIs(ext)) return true;
    return false;
}

AssetCapabilityReport USDLoader::staticCapabilities() const noexcept {
    AssetCapabilityReport r;
    // Geometry — UsdGeomMesh + Cube/Sphere/Cylinder primitives; no tangents
    // (USD rarely bakes them); displayColor is our vertex-color path.
    r.hasIndexedMeshes = true;
    r.hasVertexNormals = true;
    r.hasVertexUVs     = true;
    r.hasVertexColors  = true;   // displayColor / displayOpacity primvars

    // Materials — UsdPreviewSurface translation
    r.hasPBRMetallicRoughness     = true;
    r.hasEmissive                 = true;
    r.hasBaseColorTexture         = true;
    r.hasMetallicRoughnessTexture = true;
    r.hasNormalTexture            = true;
    r.hasOcclusionTexture         = true;
    r.hasEmissiveTexture          = true;
    r.hasAlphaMaskCutoff          = true;     // opacityThreshold > 0
    r.hasAlphaBlend               = true;     // opacity < 1 with no threshold
    r.hasIor                      = true;
    r.hasClearcoat                = true;

    // Lights — UsdLux schema
    r.hasDirectionalLights = true;
    r.hasPointLights       = true;
    r.hasSpotLights        = true;
    r.hasAreaLights        = true;            // RectLight + DiskLight

    // Embedded — USDZ archive members extracted via ArResolver
    r.hasEmbeddedTextures  = true;
    
    // EXT_mesh_gpu_instancing — UsdGeomPointInstancer extraction
    r.hasGpuInstancing = true;
    
    return r;
}

bool USDLoader::load(std::string_view path, FormatLoadOutcome& out) {
    out.success = false;
    out.scene   = Scene{};
    out.scene.sourcePath   = std::string(path);
    out.scene.sourceFormat = "USD";

    PxrStageRefPtr stage;
    try {
        stage = PXR_NS::UsdStage::Open(std::string(path));
    } catch (const std::exception& e) {
        out.diagnostics.push_back({LoadDiagnostic::Severity::Error,
                                    std::string("UsdStage::Open threw: ") + e.what()});
        return false;
    } catch (...) {
        out.diagnostics.push_back({LoadDiagnostic::Severity::Error,
                                    "UsdStage::Open threw unknown exception"});
        return false;
    }
    if (!stage) {
        out.diagnostics.push_back({LoadDiagnostic::Severity::Error,
                                    "UsdStage::Open returned null"});
        return false;
    }

    // .usdz extension hint — surfaces in logs.
    if (path.size() >= 5 &&
        (path.substr(path.size() - 5) == ".usdz" || path.substr(path.size() - 5) == ".USDZ")) {
        out.scene.sourceFormat = "USDZ";
    }

    captureStageMetadata(stage, out.scene);

    // Per-thread material-extractor cache holds TextureIndex values into
    // the previous load's Scene::textures. Reset before traversing the
    // new stage or we'd alias indices across two unrelated scenes.
    resetMaterialExtractorCache();

    std::atomic<std::size_t> skipped{0};
    std::atomic<std::size_t> handled{0};
    std::atomic<std::size_t> threw{0};   // tryPerPrim exceptions only — health signal

    std::vector<PxrPrim> prims;
    for (const PxrPrim& prim : stage->Traverse()) {
        prims.push_back(prim);
    }

    std::mutex outMutex;

    std::for_each(std::execution::par, prims.begin(), prims.end(), [&](const PxrPrim& prim) {
        // Skip un-loaded prims, instances we can't resolve, and inactive
        // ones — none of these are errors.
        if (!prim || !prim.IsActive()) { ++skipped; return; }
        if (prim.IsInstance() || prim.IsInPrototype()) { ++skipped; return; }

        // Visibility — UsdGeomImageable is the schema for "is this
        // visible?". Skip invisible prims silently.
        if (auto imageable = PXR_NS::UsdGeomImageable(prim)) {
            const PXR_NS::TfToken vis = imageable.ComputeVisibility();
            if (vis == PXR_NS::UsdGeomTokens->invisible) { ++skipped; return; }
        }

        bool ok = false;

        // Lights first — the LightAPI schema is applied to a prim, not a
        // prim type, so it can co-exist with geometry on the same path.
        // We extract the light independently of the geometry dispatch.
        if (prim.HasAPI<PXR_NS::UsdLuxLightAPI>()) {
            std::size_t localThrew = 0;
            ok |= tryPerPrim(prim, "lightAPI", [&]() {
                return extractLight(prim, nullptr, out.scene, out.extractedCapabilities, outMutex);
            }, &localThrew);
            if (localThrew) threw += localThrew;
        }

        // Geometry dispatch — exactly one of these matches per prim.
        if (prim.IsA<PXR_NS::UsdGeomMesh>()) {
            std::size_t localThrew = 0;
            ok |= tryPerPrim(prim, "extractMesh", [&]() {
                return extractMesh(prim, out.scene, out.extractedCapabilities, outMutex);
            }, &localThrew);
            if (localThrew) threw += localThrew;
        } else if (prim.IsA<PXR_NS::UsdGeomCube>()) {
            std::size_t localThrew = 0;
            ok |= tryPerPrim(prim, "extractCube", [&]() {
                return extractCube(prim, out.scene, out.extractedCapabilities, outMutex);
            }, &localThrew);
            if (localThrew) threw += localThrew;
        } else if (prim.IsA<PXR_NS::UsdGeomSphere>()) {
            std::size_t localThrew = 0;
            ok |= tryPerPrim(prim, "extractSphere", [&]() {
                return extractSphere(prim, out.scene, out.extractedCapabilities, outMutex);
            }, &localThrew);
            if (localThrew) threw += localThrew;
        } else if (prim.IsA<PXR_NS::UsdGeomCylinder>()) {
            std::size_t localThrew = 0;
            ok |= tryPerPrim(prim, "extractCylinder", [&]() {
                return extractCylinder(prim, out.scene, out.extractedCapabilities, outMutex);
            }, &localThrew);
            if (localThrew) threw += localThrew;
        } else if (prim.IsA<PXR_NS::UsdGeomPointInstancer>()) {
            std::size_t localThrew = 0;
            ok |= tryPerPrim(prim, "extractPointInstancer", [&]() {
                return extractPointInstancer(prim, out.scene, out.extractedCapabilities, outMutex);
            }, &localThrew);
            if (localThrew) threw += localThrew;
        }

        if (ok) ++handled; else ++skipped;
    });

    if (skipped > 0) {
        char buf[200];
        std::snprintf(buf, sizeof(buf),
            "USD load: %zu prim(s) handled, %zu skipped (inactive/invisible/instance/no-handler), %zu threw",
            handled.load(), skipped.load() - threw.load(), threw.load());
        out.diagnostics.push_back({LoadDiagnostic::Severity::Info, buf});
    }
    // Health signal: any prim throwing during extraction is worth a
    // Warning (not an Info), even when the stage as a whole has handled
    // prims. A stage where every prim threw is escalated by the success
    // gate at the bottom of this function.
    if (threw > 0) {
        char buf[160];
        std::snprintf(buf, sizeof(buf),
            "USD load: %zu prim(s) threw during extraction — see BoundaryDropLogger output for per-prim cause",
            threw.load());
        out.diagnostics.push_back({LoadDiagnostic::Severity::Warning, buf});
    }
    if (handled == 0 && threw > 0) {
        out.diagnostics.push_back({LoadDiagnostic::Severity::Error,
            "USD load: every prim threw — stage is unrecoverable (success=false)"});
    }

    // pxr stage closes when the RefPtr drops — explicit reset is for
    // self-documentation more than necessity.
    stage.Reset();

    out.success = !out.scene.objects.empty() || !out.scene.lights.empty();
    return out.success;
}

}  // namespace mgfx::scene::usd
