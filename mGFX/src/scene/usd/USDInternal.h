#pragma once
//
// mgfx/src/scene/usd/USDInternal.h — pxr-using helpers shared by the
// USD loader's split TUs (USDLoader.cpp + USDMeshUploader.cpp +
// USDMaterialExtractor.cpp + USDLightExtractor.cpp).
//
// This header is internal to the implementation — never installed and
// never included from public headers. It assumes `MGFX_HAS_USD` so the
// CMake-side conditional compilation of the .cpp files is the only gate.
//
// Why a shared header?
//   Keeps the four .cpp files focused on their single concern (mesh
//   upload, material extraction, light extraction, orchestration) while
//   sharing the small set of pxr-side utilities they all need: a Scene
//   accumulator that one-call appends a SceneObject + the per-prim
//   try/catch wrapper that gives mainline its "one bad prim doesn't kill
//   the whole stage" property.
//
// Note: pxr types are heavyweight to compile (each `#include
// "pxr/usd/usdGeom/mesh.h"` pulls ~200 KLoC of templates). The split
// across four TUs is deliberately so each TU pays a slice of the cost
// instead of the full set in one massive Engine.cpp-class compile.
// ───────────────────────────────────────────────────────────────────────────

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <mutex>

#include <pxr/pxr.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usd/prim.h>

#include "mgfx/scene/AssetCapabilityReport.h"
#include "mgfx/scene/Scene.h"

namespace mgfx::scene::usd {

// All the pxr types used here live in the global PXR_NS namespace
// (typically `pxr`). The `using namespace` is restricted to .cpp scope
// to avoid leaking it into other headers; we expose explicit aliases for
// the common types so internal code is self-documenting.
using PxrStageRefPtr = PXR_NS::UsdStageRefPtr;
using PxrPrim        = PXR_NS::UsdPrim;
using PxrSdfPath     = PXR_NS::SdfPath;

// ─── USDMeshUploader (defined in src/scene/usd/USDMeshUploader.cpp) ──────
// Translate one geometry prim into a Scene::object + Scene::mesh +
// Scene::material + (potentially) Scene::texture entries. Returns true on
// success; false on any per-prim failure (an internal try/catch already
// logged the cause). The caller treats false as "skip this prim" — never
// fatal for the stage as a whole.
//
// `extractMesh` handles UsdGeomMesh; `extractCube`/`extractSphere`/
// `extractCylinder` handle the matching schema-typed primitives.
bool extractMesh    (const PxrPrim& prim, Scene& outScene, AssetCapabilityReport& caps, std::mutex& outMutex, const math::mat4* overrideWorld = nullptr, const std::vector<math::mat4>* instMats = nullptr);
bool extractCube    (const PxrPrim& prim, Scene& outScene, AssetCapabilityReport& caps, std::mutex& outMutex, const math::mat4* overrideWorld = nullptr, const std::vector<math::mat4>* instMats = nullptr);
bool extractSphere  (const PxrPrim& prim, Scene& outScene, AssetCapabilityReport& caps, std::mutex& outMutex, const math::mat4* overrideWorld = nullptr, const std::vector<math::mat4>* instMats = nullptr);
bool extractCylinder(const PxrPrim& prim, Scene& outScene, AssetCapabilityReport& caps, std::mutex& outMutex, const math::mat4* overrideWorld = nullptr, const std::vector<math::mat4>* instMats = nullptr);
bool extractPointInstancer(const PxrPrim& prim, Scene& outScene, AssetCapabilityReport& caps, std::mutex& outMutex);

// ─── USDMaterialExtractor (defined in src/scene/usd/USDMaterialExtractor.cpp) ─
// Walk UsdShadeMaterialBindingAPI → UsdPreviewSurface, extract scalar
// factors + connected UsdUVTexture inputs into a MaterialDef + new
// TextureSource entries appended to outScene. Returns true if a
// UsdPreviewSurface was found and translated — the caller decides
// whether to fall back to displayColor when this returns false.
//
// The MaterialDef is APPENDED to outScene.materials and the returned
// index is the new slot. Returns kInvalidIndex on no-binding-found.
MaterialIndex extractMaterial(const PxrPrim& prim, Scene& outScene,
                                AssetCapabilityReport& caps, std::mutex& outMutex);

// Reset the per-thread texture-dedup cache used by extractMaterial. Must
// be called by USDLoader before traversing each new stage — the cache
// holds Scene-scoped TextureIndex values that are invalid across loads.
void resetMaterialExtractorCache();

// ─── USDLightExtractor (defined in src/scene/usd/USDLightExtractor.cpp) ──
// If `prim` carries the UsdLuxLightAPI schema, append a LightDescriptor to
// outScene.lights with world-space transform from `xformCache`. Returns
// true on extraction.
//
// `xformCache` is opaque to the caller (a `pxr::UsdGeomXformCache*`
// passed through a void* to keep this header pxr-light). The
// implementation casts back inside the .cpp.
bool extractLight(const PxrPrim& prim, void* xformCache,
                   Scene& outScene, AssetCapabilityReport& caps, std::mutex& outMutex);

}  // namespace mgfx::scene::usd
