#pragma once

// ShadowUniformPacker.h — Pure, NaN-safe PSSM cascade split, world-origin texel-snapped
// cascade light-space matrix, and shadow-atlas tile projection packers.
//
// Architectural Contract:
//   - Zero Vulkan handle or device dependencies; directly unit-testable on the CPU.
//   - Eliminates sub-texel shadow-edge swimming under XR head translation and rotation by:
//       1. Quantizing cascade bounding-sphere radius (`ceil(r * 16) / 16`) so
//          `worldUnitsPerTexel` does not breathe when the camera rotates.
//       2. Snapping the light-view translation column (`V[3].xy`, i.e., the light-space
//          position of the world origin `(0, 0, 0)`) to exact integer multiples of
//          `worldUnitsPerTexel` in a single `lookAt` pass without calling `glm::inverse(V)`.
//   - Hoists camera `invView` and `tan(0.5 * fovY)` outside the 3-cascade loop.

#include "mgfx/Camera.h"
#include "mgfx/math/Projection.h"
#include "mgfx/math/Types.h"
#include "mgfx/pbr/Light.h"
#include "mgfx/pbr/RenderSchema.h"
#include "mgfx/pbr/ViewUniformPacker.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace mgfx::pbr {

[[nodiscard]] inline bool isVec3Finite(const math::vec3& v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

[[nodiscard]] inline math::vec3 computeSafeCascadeSplits(
    float zNear, float zFar, float lambda = 0.65f,
    std::uint32_t activeCascades = kNumShadowCascades) noexcept {
    const float safeNear = std::max(
        (std::isfinite(zNear) && zNear > 1e-4f) ? zNear : 0.1f, 1e-4f);
    const float safeFar = std::max(
        (std::isfinite(zFar) && zFar > safeNear + 1e-3f) ? zFar : (safeNear + 50.0f),
        safeNear + 1e-3f);
    if (activeCascades == 1u) {
        const float singleSplit = std::max(safeNear + 1e-3f, std::min(safeFar, 22.0f));
        return math::vec3(singleSplit);
    }
    const float safeLambda = std::isfinite(lambda)
        ? std::clamp(lambda, 0.0f, 1.0f)
        : 0.65f;

    const std::uint32_t N = std::clamp<std::uint32_t>(activeCascades, 1u, kNumShadowCascades);
    math::vec3 out(safeFar);
    const float ratio = safeFar / safeNear;
    for (std::uint32_t i = 1; i <= N; ++i) {
        const float p = static_cast<float>(i) / static_cast<float>(N);
        const float logS = safeNear * std::pow(ratio, p);
        const float uniS = safeNear + (safeFar - safeNear) * p;
        const float split = safeLambda * logS + (1.0f - safeLambda) * uniS;
        if (i - 1u < 3u) {
            out[static_cast<glm::length_t>(i - 1u)] =
                std::isfinite(split) ? split : uniS;
        }
    }
    return out;
}

[[nodiscard]] inline std::array<math::vec3, 8> computeFrustumSliceCornersWorld(
    const math::mat4& invView,
    float tanHalfFovY,
    float aspect,
    float zNear,
    float zFar) noexcept {
    const float safeTan = (std::isfinite(tanHalfFovY) && tanHalfFovY > 1e-4f)
        ? tanHalfFovY
        : std::tan(0.5f * math::radians(60.0f));
    const float safeAspect = (std::isfinite(aspect) && aspect > 1e-4f) ? aspect : 1.0f;
    const float safeNear = (std::isfinite(zNear) && zNear > 1e-4f) ? zNear : 0.1f;
    const float safeFar = (std::isfinite(zFar) && zFar > safeNear) ? zFar : (safeNear + 1.0f);

    const float nh = safeNear * safeTan;
    const float nw = nh * safeAspect;
    const float fh = safeFar * safeTan;
    const float fw = fh * safeAspect;

    const math::vec3 cornersV[8] = {
        { -nw, -nh, -safeNear }, {  nw, -nh, -safeNear },
        {  nw,  nh, -safeNear }, { -nw,  nh, -safeNear },
        { -fw, -fh, -safeFar  }, {  fw, -fh, -safeFar  },
        {  fw,  fh, -safeFar  }, { -fw,  fh, -safeFar  },
    };
    std::array<math::vec3, 8> out{};
    for (std::size_t i = 0; i < 8; ++i) {
        const math::vec3 w = math::vec3(invView * math::vec4(cornersV[i], 1.0f));
        out[i] = isVec3Finite(w) ? w : cornersV[i];
    }
    return out;
}

// ============================================================================
// [EDUCATIONAL: World-Origin Texel-Snapped Cascade Orthographic Projection]
// ----------------------------------------------------------------------------
// A directional shadow cascade covers a view-frustum slice with bounding sphere
// `(centroid, radius)`. Two sources of temporal instability ("shadow swimming")
// occur when the XR headset or camera translates/rotates:
//   1. Scale Breathing: Floating-point variations in `corners` slightly alter
//      `radius`, changing `worldUnitsPerTexel = (2 * radius) / shadowMapSize`.
//      Quantizing `radius = ceil(radius * 16) / 16` locks the texel scale.
//   2. Sub-Texel Translation Drift: In `V = lookAt(centroid + dirN * d, centroid, up)`,
//      the upper-left 3x3 rotation basis `(s, u, -dirN)` depends ONLY on the
//      directional light's world direction (`dirN`), while `V * vec4(centroid, 1)`
//      is identically `(0, 0, -d)`. To anchor the shadow texel grid in world
//      space, we snap `V[3].x` and `V[3].y` (the light-space coordinates of the
//      world origin `(0, 0, 0)`) to integer multiples of `worldUnitsPerTexel`.
//      Every static world point `p` then projects to:
//        texel_xy(p) = dot_basis(p) / worldUnitsPerTexel + integer_offset + N/2
//      whose fractional texel coordinate is 100% invariant to camera motion!
// ============================================================================
[[nodiscard]] inline math::mat4 computeSnappedCascadeLightSpaceMatrix(
    const std::array<math::vec3, 8>& corners,
    const math::vec3& dirToSun,
    std::uint32_t shadowMapSize) noexcept {
    const math::vec3 dirN = safeNormalizeLightVector(
        dirToSun, math::vec3(0.0f, 1.0f, 0.0f));
    const math::vec3 up = (std::abs(dirN.y) > 0.99f)
        ? math::vec3(1.0f, 0.0f, 0.0f)
        : math::vec3(0.0f, 1.0f, 0.0f);

    math::vec3 centroid(0.0f);
    for (const auto& c : corners) {
        if (isVec3Finite(c)) centroid += c;
    }
    centroid *= (1.0f / 8.0f);
    if (!isVec3Finite(centroid)) centroid = math::vec3(0.0f);

    float radius = 0.0f;
    for (const auto& c : corners) {
        if (isVec3Finite(c)) {
            radius = std::max(radius, glm::length(c - centroid));
        }
    }
    radius = (std::isfinite(radius) && radius > 0.5f)
        ? (std::ceil(radius * 16.0f) / 16.0f)
        : 0.5f;

    const float safeMapSize = static_cast<float>(std::max<std::uint32_t>(1u, shadowMapSize));
    const float worldUnitsPerTexel = (2.0f * radius) / safeMapSize;

    const math::vec3 lightEye = centroid + dirN * (radius * 1.5f);
    math::mat4 V = math::lookAt(lightEye, centroid, up);
    if (worldUnitsPerTexel > 1e-6f && std::isfinite(worldUnitsPerTexel)) {
        V[3].x = std::floor(V[3].x / worldUnitsPerTexel + 0.5f) * worldUnitsPerTexel;
        V[3].y = std::floor(V[3].y / worldUnitsPerTexel + 0.5f) * worldUnitsPerTexel;
    }

    const float h = radius;
    const math::mat4 P = math::orthoVk(-h, h, -h, h, 0.0f, radius * 5.0f);
    const math::mat4 VP = P * V;
    return isMat4Finite(VP) ? VP : math::mat4(1.0f);
}

[[nodiscard]] inline bool resolveFirstDirectionalSunFromBlock(
    const LightsBlock* lb,
    math::vec3& outDirToSun) noexcept {
    if (!lb || lb->activeCount == 0u) return false;
    const std::uint32_t spanLimit = std::min<std::uint32_t>(
        lb->activeCount, kMaxActiveLights);
    for (std::uint32_t i = 0; i < spanLimit; ++i) {
        if (static_cast<int>(lb->lights[i].positionKind.w) ==
            static_cast<int>(LightKind::Directional)) {
            outDirToSun = safeNormalizeLightVector(
                math::vec3(lb->lights[i].positionKind),
                math::vec3(0.0f, 1.0f, 0.0f));
            return true;
        }
    }
    return false;
}

[[nodiscard]] inline std::array<math::mat4, kNumShadowCascades>
computeCascadeLightSpaceMatricesPack(
    const LightsBlock* lb,
    const Camera& cam,
    float aspect,
    float maxShadowZFar,
    std::uint32_t shadowMapSize,
    float splitLambda = 0.65f,
    bool* outValid = nullptr,
    std::uint32_t activeCascadeCount = kNumShadowCascades) noexcept {
    std::array<math::mat4, kNumShadowCascades> out{};
    out.fill(math::mat4(1.0f));
    if (outValid) *outValid = false;

    math::vec3 dirN(0.0f, 1.0f, 0.0f);
    if (!resolveFirstDirectionalSunFromBlock(lb, dirN)) return out;

    const math::mat4 invView = resolveCameraToWorldMatrix(cam);
    const float safeFov = (std::isfinite(cam.fovYRad) &&
                           cam.fovYRad >= math::radians(1.0f) &&
                           cam.fovYRad <= math::radians(179.0f))
        ? cam.fovYRad
        : math::radians(60.0f);
    const float tanHalfFovY = std::tan(0.5f * safeFov);

    const float camNear = (std::isfinite(cam.znear) && cam.znear > 1e-4f)
        ? cam.znear
        : 0.1f;
    const float safeMaxShadowFar = (std::isfinite(maxShadowZFar) && maxShadowZFar > camNear)
        ? maxShadowZFar
        : 100.0f;
    const float camFar = (std::isfinite(cam.zfar) && cam.zfar > camNear)
        ? std::min(cam.zfar, safeMaxShadowFar)
        : safeMaxShadowFar;

    if (activeCascadeCount == 1u) {
        // Single-cascade VR mode (Mobile High / Quest 3 Room 01): fit cascade 0
        // across [camNear, min(camFar, 22.0m)] so the entire 15m x 22m dojo
        // chamber receives crisp, texel-snapped shadows without truncating at
        // the 3-cascade near split (~3.95m) or diluting texel density to 100m.
        constexpr float kSingleCascadeMaxFarM = 22.0f;
        const float singleFar = std::max(camNear + 1e-3f, std::min(camFar, kSingleCascadeMaxFarM));
        const auto corners = computeFrustumSliceCornersWorld(
            invView, tanHalfFovY, aspect, camNear, singleFar);
        out[0] = computeSnappedCascadeLightSpaceMatrix(
            corners, dirN, shadowMapSize);
        out[1] = out[0];
        out[2] = out[0];
        if (outValid) *outValid = true;
        return out;
    }

    const std::uint32_t clampedCascades =
        std::clamp<std::uint32_t>(activeCascadeCount, 1u, kNumShadowCascades);
    const math::vec3 splits = computeSafeCascadeSplits(
        camNear, camFar, splitLambda, clampedCascades);
    const float bounds[kNumShadowCascades + 1] = {
        camNear, splits.x, splits.y, splits.z,
    };

    for (std::uint32_t i = 0; i < clampedCascades; ++i) {
        const auto corners = computeFrustumSliceCornersWorld(
            invView, tanHalfFovY, aspect, bounds[i], bounds[i + 1]);
        out[i] = computeSnappedCascadeLightSpaceMatrix(
            corners, dirN, shadowMapSize);
    }
    for (std::uint32_t i = clampedCascades; i < kNumShadowCascades; ++i) {
        out[i] = out[clampedCascades - 1u];
    }
    if (outValid) *outValid = true;
    return out;
}

[[nodiscard]] inline math::mat4 computeShadowAtlasTileMatrix(
    const LightDescriptor& d,
    float shadowCameraDistance,
    float shadowOrthoHalfExtent,
    float shadowZNear,
    float shadowZFar,
    bool* outAdmitted = nullptr) noexcept {
    if (outAdmitted) *outAdmitted = false;
    if (!d.castsShadow) return math::mat4(1.0f);

    const float safeNear = (std::isfinite(shadowZNear) && shadowZNear > 1e-4f)
        ? shadowZNear
        : 0.1f;
    const float safeFar = (std::isfinite(shadowZFar) && shadowZFar > safeNear + 1e-3f)
        ? shadowZFar
        : (safeNear + 50.0f);

    math::mat4 lightVP(1.0f);
    if (d.kind == LightKind::Directional) {
        const math::vec3 toLight = -safeNormalizeLightVector(
            d.positionOrDirection, math::vec3(0.0f, -1.0f, 0.0f));
        const float safeDist = (std::isfinite(shadowCameraDistance) && shadowCameraDistance > 0.1f)
            ? shadowCameraDistance
            : 25.0f;
        const math::vec3 lightEye = toLight * safeDist;
        const math::vec3 up = (std::abs(toLight.y) > 0.99f)
            ? math::vec3(1.0f, 0.0f, 0.0f)
            : math::vec3(0.0f, 1.0f, 0.0f);
        const math::mat4 V = math::lookAt(lightEye, math::vec3(0.0f), up);
        const float h = (std::isfinite(shadowOrthoHalfExtent) && shadowOrthoHalfExtent > 0.1f)
            ? shadowOrthoHalfExtent
            : 15.0f;
        const math::mat4 P = math::orthoVk(-h, h, -h, h, safeNear, safeFar);
        lightVP = P * V;
    } else if (d.kind == LightKind::Spot) {
        const math::vec3 pos = isVec3Finite(d.positionOrDirection)
            ? d.positionOrDirection
            : math::vec3(0.0f);
        const math::vec3 dir = safeNormalizeLightVector(
            d.spotDirection, math::vec3(0.0f, -1.0f, 0.0f));
        const math::vec3 up = (std::abs(dir.y) > 0.99f)
            ? math::vec3(1.0f, 0.0f, 0.0f)
            : math::vec3(0.0f, 1.0f, 0.0f);
        const math::mat4 V = math::lookAt(pos, pos + dir, up);
        const float rawCone = std::isfinite(d.outerConeRadians)
            ? d.outerConeRadians
            : math::radians(45.0f);
        const float fov = std::clamp(
            2.0f * rawCone, math::radians(2.0f), math::radians(170.0f));
        const float zFar = (std::isfinite(d.rangeMeters) && d.rangeMeters > safeNear + 1e-3f)
            ? d.rangeMeters
            : safeFar;
        const math::mat4 P = math::perspectiveVk(fov, 1.0f, safeNear, zFar);
        lightVP = P * V;
    } else {
        return math::mat4(1.0f);
    }

    if (!isMat4Finite(lightVP)) return math::mat4(1.0f);
    if (outAdmitted) *outAdmitted = true;
    return lightVP;
}

[[nodiscard]] inline std::uint32_t assignShadowAtlasTilesPack(
    const LightSourceRegistry& reg,
    std::uint32_t lightSpan,
    float shadowCameraDistance,
    float shadowOrthoHalfExtent,
    float shadowZNear,
    float shadowZFar,
    std::array<math::mat4, kMaxShadowedLights>& outMatrices,
    GPULightBlock* ioPackedLights = nullptr) noexcept {
    outMatrices.fill(math::mat4(1.0f));
    const std::uint32_t spanLimit = std::min<std::uint32_t>(
        lightSpan <= kMaxLightSlots ? lightSpan : reg.occupiedSpan(),
        static_cast<std::uint32_t>(kMaxLightSlots));
    std::uint32_t shadowedLightCount = 0;
    for (std::uint32_t s = 0;
         s < spanLimit && shadowedLightCount < kMaxShadowedLights;
         ++s) {
        bool admitted = false;
        const math::mat4 lightVP = computeShadowAtlasTileMatrix(
            reg.slots[s],
            shadowCameraDistance,
            shadowOrthoHalfExtent,
            shadowZNear,
            shadowZFar,
            &admitted);
        if (!admitted) continue;

        if (ioPackedLights != nullptr) {
            ioPackedLights[s].areaUp.w = static_cast<float>(shadowedLightCount);
        }
        outMatrices[shadowedLightCount] = lightVP;
        ++shadowedLightCount;
    }
    return shadowedLightCount;
}

struct FirstDirectionalSunInfo {
    math::vec3 dirToSun{0.0f, 1.0f, 0.0f};
    math::vec3 preMultipliedColor{0.0f};
    bool found = false;
};

[[nodiscard]] inline FirstDirectionalSunInfo resolveFirstDirectionalSun(
    const LightSourceRegistry& reg,
    std::uint32_t lightSpan = static_cast<std::uint32_t>(kMaxLightSlots) + 1u) noexcept {
    FirstDirectionalSunInfo out{};
    const std::uint32_t spanLimit = std::min<std::uint32_t>(
        lightSpan <= kMaxLightSlots ? lightSpan : reg.occupiedSpan(),
        static_cast<std::uint32_t>(kMaxLightSlots));
    for (std::uint32_t s = 0; s < spanLimit; ++s) {
        const auto& d = reg.slots[s];
        if (d.kind != LightKind::Directional) continue;
        const float lenSq = glm::dot(d.positionOrDirection, d.positionOrDirection);
        if (!(lenSq > 1e-8f) || !(lenSq < 1e30f)) continue;
        out.dirToSun = -safeNormalizeLightVector(
            d.positionOrDirection, math::vec3(0.0f, -1.0f, 0.0f));
        out.preMultipliedColor = safeLightColorRadiance(d);
        out.found = true;
        break;
    }
    return out;
}

// Slice 78 — authored secondary directional fill. Returns the SECOND valid
// Directional slot (the first one is the key sun consumed by
// `resolveFirstDirectionalSun`). Stage-1 (bounded analytical, no light
// clusters) uses it instead of its hardcoded studio fill vector so outdoor
// rooms (e.g. Forest Lichtung 02 Astra's `astra-canopy-fill`) keep their
// authored counter-light without reading the LightsBlock SSBO per fragment.
[[nodiscard]] inline FirstDirectionalSunInfo resolveSecondDirectionalFill(
    const LightSourceRegistry& reg,
    std::uint32_t lightSpan = static_cast<std::uint32_t>(kMaxLightSlots) + 1u) noexcept {
    FirstDirectionalSunInfo out{};
    const std::uint32_t spanLimit = std::min<std::uint32_t>(
        lightSpan <= kMaxLightSlots ? lightSpan : reg.occupiedSpan(),
        static_cast<std::uint32_t>(kMaxLightSlots));
    bool keySeen = false;
    for (std::uint32_t s = 0; s < spanLimit; ++s) {
        const auto& d = reg.slots[s];
        if (d.kind != LightKind::Directional) continue;
        const float lenSq = glm::dot(d.positionOrDirection, d.positionOrDirection);
        if (!(lenSq > 1e-8f) || !(lenSq < 1e30f)) continue;
        if (!keySeen) { keySeen = true; continue; }
        out.dirToSun = -safeNormalizeLightVector(
            d.positionOrDirection, math::vec3(0.0f, -1.0f, 0.0f));
        out.preMultipliedColor = safeLightColorRadiance(d);
        out.found = true;
        break;
    }
    return out;
}

}  // namespace mgfx::pbr

