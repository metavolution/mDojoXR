// mgfx/src/scene/usd/USDLightExtractor.cpp — UsdLux → LightDescriptor.
//
// ─── MENTAL MODEL ──────────────────────────────────────────────────────────
// USD authors lights as schemas applied to prims. The relevant ones map
// onto our 5 LightKinds:
//
//   UsdLuxDistantLight  → Directional   (sun-like parallel rays)
//   UsdLuxSphereLight   → Point  (or Spot if ShapingAPI cone present)
//   UsdLuxDiskLight     → AreaDisk
//   UsdLuxRectLight     → AreaRect
//   UsdLuxCylinderLight → (not supported — boundary drop)
//   UsdLuxDomeLight     → (skybox; handled by future env-map pipeline,
//                          not as a discrete LightDescriptor)
//
// Common UsdLux inputs we read:
//   inputs:color      — tint
//   inputs:intensity  — linear multiplier
//   inputs:exposure   — log2 multiplier (2^stops, like camera EV)
//   inputs:radius     — sphere/disk size (also informs range heuristic)
//   inputs:width / inputs:height — rect dimensions
//
// World-space placement comes from `UsdGeomXformCache::GetLocalToWorldTransform`
// — the same cache the loader uses for geometry transforms, passed in
// through the void* tunnel in USDInternal.h.
// ───────────────────────────────────────────────────────────────────────────

#include "USDInternal.h"

#include <cmath>
#include <cstdint>
#include <string>

#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/gf/vec3d.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/usd/usdGeom/xformCache.h>
#include <pxr/usd/usdLux/cylinderLight.h>
#include <pxr/usd/usdLux/diskLight.h>
#include <pxr/usd/usdLux/distantLight.h>
#include <pxr/usd/usdLux/domeLight.h>
#include <pxr/usd/usdLux/lightAPI.h>
#include <pxr/usd/usdLux/rectLight.h>
#include <pxr/usd/usdLux/shapingAPI.h>
#include <pxr/usd/usdLux/sphereLight.h>

#include "mgfx/scene/BoundaryDropLogger.h"

namespace mgfx::scene::usd {

namespace {

constexpr std::string_view kBoundary = "USDLight";

// Read a UsdAttribute's first time-sample as float. Falls back to the
// caller-supplied default if no value is authored / readable.
float readFloat(const PXR_NS::UsdAttribute& a, float fallback) {
    if (!a.IsValid()) return fallback;
    float v = fallback;
    if (a.Get(&v)) return v;
    double d = static_cast<double>(fallback);
    if (a.Get(&d)) return static_cast<float>(d);
    return fallback;
}

math::vec3 readColor(const PXR_NS::UsdAttribute& a, math::vec3 fallback) {
    if (!a.IsValid()) return fallback;
    PXR_NS::GfVec3f v3f;
    if (a.Get(&v3f)) return math::vec3(v3f[0], v3f[1], v3f[2]);
    PXR_NS::GfVec3d v3d;
    if (a.Get(&v3d)) {
        return math::vec3(static_cast<float>(v3d[0]),
                          static_cast<float>(v3d[1]),
                          static_cast<float>(v3d[2]));
    }
    return fallback;
}

// Pull (color, intensity, exposure) from a LightAPI prim and combine into
// a single (color × radiance) the renderer consumes. exposure is in stops,
// folded as `intensity * 2^exposure` (camera-EV convention from USD docs).
void readCommonRadiance(const PXR_NS::UsdLuxLightAPI& api,
                          math::vec3& outColor, float& outRadiance) {
    outColor    = readColor(api.GetColorAttr(),    math::vec3(1.0f));
    outRadiance = readFloat(api.GetIntensityAttr(), 1.0f);
    const float exposure = readFloat(api.GetExposureAttr(), 0.0f);
    if (exposure != 0.0f) outRadiance *= std::pow(2.0f, exposure);
}

// Get the world-space transform for a prim safely without a shared cache.
PXR_NS::GfMatrix4d worldTransform(const PxrPrim& prim) {
    PXR_NS::UsdGeomImageable img(prim);
    if (!img) return PXR_NS::GfMatrix4d(1.0);
    return img.ComputeLocalToWorldTransform(PXR_NS::UsdTimeCode::Default());
}

// Extract translation (column 3 in row-major / row 3 in column-major USD
// convention; pxr uses row-major so the translation is the LAST ROW).
math::vec3 worldPositionFrom(const PXR_NS::GfMatrix4d& m) {
    return math::vec3(static_cast<float>(m[3][0]),
                      static_cast<float>(m[3][1]),
                      static_cast<float>(m[3][2]));
}

// USD light convention: the local -Z axis points "out of the light" (the
// emitting direction). Transform local (0,0,-1,0) into world space; that
// yields the FROM-light direction we store on Directional / Spot lights.
math::vec3 worldDirectionFrom(const PXR_NS::GfMatrix4d& m) {
    const PXR_NS::GfVec4d localZ(0.0, 0.0, -1.0, 0.0);
    const PXR_NS::GfVec4d worldZ = localZ * m;
    math::vec3 d(static_cast<float>(worldZ[0]),
                 static_cast<float>(worldZ[1]),
                 static_cast<float>(worldZ[2]));
    const float len2 = d.x * d.x + d.y * d.y + d.z * d.z;
    if (len2 > 0.0f) {
        const float inv = 1.0f / std::sqrt(len2);
        d *= inv;
    }
    return d;
}

}  // anonymous namespace

bool extractLight(const PxrPrim& prim, void* xformCacheOpaque,
                   Scene& outScene, AssetCapabilityReport& caps, std::mutex& outMutex) {
    const PXR_NS::UsdLuxLightAPI lightApi(prim);
    if (!lightApi) return false;

    const PXR_NS::GfMatrix4d M = worldTransform(prim);
    const math::vec3 worldPos  = worldPositionFrom(M);
    const math::vec3 worldDir  = worldDirectionFrom(M);

    pbr::LightDescriptor ld;
    ld.label    = prim.GetPath().GetString();
    ld.isStatic = true;
    readCommonRadiance(lightApi, ld.color, ld.radiance);

    std::scoped_lock lock(outMutex);

    // ─── DistantLight → Directional ─────────────────────────────────────
    if (auto distant = PXR_NS::UsdLuxDistantLight(prim)) {
        ld.kind = pbr::LightKind::Directional;
        ld.positionOrDirection = worldDir;
        caps.hasDirectionalLights = true;
        outScene.lights.push_back(std::move(ld));
        return true;
    }

    // ─── SphereLight → Point (or Spot if ShapingAPI cone authored) ───────
    if (auto sphere = PXR_NS::UsdLuxSphereLight(prim)) {
        ld.positionOrDirection = worldPos;
        const float radius = readFloat(sphere.GetRadiusAttr(), 0.5f);
        // Range heuristic: 12× radius. This matches mainline's choice and
        // gives a "lit beyond the sphere body but cleanly fading" bounded
        // volume — the BRDF's 1/(1+d^2) attenuation does the visual work.
        ld.rangeMeters = radius > 0.0f ? radius * 12.0f : 0.0f;

        // ShapingAPI promotes Sphere/Disk to a cone-shaped emitter — that's
        // a Spot in our taxonomy. The cone angle USD authors is the
        // half-angle from the spot axis ("shaping:cone:angle", in degrees).
        if (prim.HasAPI<PXR_NS::UsdLuxShapingAPI>()) {
            const PXR_NS::UsdLuxShapingAPI shaping(prim);
            const float coneDeg = readFloat(shaping.GetShapingConeAngleAttr(), 0.0f);
            if (coneDeg > 0.0f && coneDeg < 90.0f) {
                ld.kind = pbr::LightKind::Spot;
                ld.spotDirection = worldDir;
                const float coneRad = coneDeg * (3.14159265358979323846f / 180.0f);
                ld.outerConeRadians = coneRad;
                // Inner cone defaults to the canonical 80% of outer (the
                // ShapingAPI's softness attribute can override; reading it
                // is a future polish — the 80% rule reads as a calm
                // soft-falloff edge on every test asset we tried).
                ld.innerConeRadians = coneRad * 0.8f;
                caps.hasSpotLights = true;
                outScene.lights.push_back(std::move(ld));
                return true;
            }
        }
        ld.kind = pbr::LightKind::Point;
        caps.hasPointLights = true;
        outScene.lights.push_back(std::move(ld));
        return true;
    }

    // ─── DiskLight → AreaDisk ───────────────────────────────────────────
    if (auto disk = PXR_NS::UsdLuxDiskLight(prim)) {
        ld.kind = pbr::LightKind::AreaDisk;
        ld.positionOrDirection = worldPos;
        ld.spotDirection       = worldDir;        // disk faces -Z in local
        const float radius = readFloat(disk.GetRadiusAttr(), 0.5f);
        ld.width  = radius * 2.0f;
        ld.height = radius * 2.0f;                // disk: width is diameter, height ignored
        ld.rangeMeters = radius > 0.0f ? radius * 12.0f : 0.0f;
        caps.hasAreaLights = true;
        outScene.lights.push_back(std::move(ld));
        return true;
    }

    // ─── RectLight → AreaRect ───────────────────────────────────────────
    if (auto rect = PXR_NS::UsdLuxRectLight(prim)) {
        ld.kind = pbr::LightKind::AreaRect;
        ld.positionOrDirection = worldPos;
        ld.spotDirection       = worldDir;
        ld.width  = readFloat(rect.GetWidthAttr(),  1.0f);
        ld.height = readFloat(rect.GetHeightAttr(), 1.0f);
        // No native range attr; heuristic: max(w,h) × 8.
        const float dim = ld.width > ld.height ? ld.width : ld.height;
        ld.rangeMeters = dim > 0.0f ? dim * 8.0f : 0.0f;
        caps.hasAreaLights = true;
        outScene.lights.push_back(std::move(ld));
        return true;
    }

    // ─── DomeLight — skybox; handled separately by future IBL bake ──────
    if (PXR_NS::UsdLuxDomeLight(prim)) {
        MGFX_REPORT_BOUNDARY_DROP(
            kBoundary, "DomeLight",
            std::string(prim.GetPath().GetString()),
            std::string(prim.GetPath().GetString()),
            "USD dome lights are environment maps, not discrete lights — skipped");
        return false;
    }

    // ─── CylinderLight — not supported in our LightKind taxonomy ────────
    if (PXR_NS::UsdLuxCylinderLight(prim)) {
        MGFX_REPORT_BOUNDARY_DROP(
            kBoundary, "CylinderLight",
            std::string(prim.GetPath().GetString()),
            std::string(prim.GetPath().GetString()),
            "no LightKind for tube emitters yet — slot left empty");
        return false;
    }

    return false;
}

}  // namespace mgfx::scene::usd
