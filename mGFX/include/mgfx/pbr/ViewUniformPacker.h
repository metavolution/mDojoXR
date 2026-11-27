#pragma once
//
// mgfx/pbr/ViewUniformPacker.h — Pure, NaN-safe ViewBlock uniform packer
//
// ============================================================================
// [EDUCATIONAL: Pure CPU -> GPU Per-View UBO Packing & Numerical Safety]
// ----------------------------------------------------------------------------
// Architectural Role:
//   `ViewBlock` (864 bytes, set = 0, binding = 2 in mesh/compute and binding = 4
//   in post-process) is read by every vertex, fragment, and lighting compute
//   shader in the frame (`mesh.vert`, `mesh.frag`, `post.frag`, `sscs.comp`,
//   `volumetric_fog_inject.comp`).
//
//   Previously, `ViewOrchestrator::writeViewUBO` constructed `ViewBlock`
//   inline with raw `glm::lookAt`, `glm::inverse(viewProjection)`, and
//   unsanitized weather/volumetric/sun scalars. Any degenerate camera input
//   (`cam.eye == cam.target`, collinear `cam.up`, zero XR quaternion) or
//   non-finite atmospheric/weather float would poison `viewProjection` or
//   `invViewProjection` with `NaN`, collapsing the entire rendered frame.
//
//   By extracting this pure, Vulkan-device-free header in `mgfx::pbr`:
//     1. Camera `lookAt`, off-center XR frustum projection, Halton TAA jitter,
//        and `invViewProjection` inversion are guarded against singularities.
//     2. Every scalar and vector written to `ViewBlock` is finite-sanitized
//        and clamped to its physically valid domain (e.g., Henyey-Greenstein
//        anisotropy `g` in `[-0.99, 0.99]`).
//     3. Per-view UBO construction is directly unit-testable in isolation
//        without creating a `VkDevice` or `vk::Buffer`.
// ============================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>

#include "mgfx/Camera.h"
#include "mgfx/math/Bounds.h"
#include "mgfx/math/Projection.h"
#include "mgfx/pbr/CameraSnapshot.h"
#include "mgfx/pbr/PostProcessUniformPacker.h"
#include "mgfx/pbr/RenderSchema.h"
#include "mgfx/pbr/Weather.h"

namespace mgfx::pbr {

struct ResolvedViewMatrices {
    math::mat4 projection{1.0f};
    math::mat4 view{1.0f};
    math::mat4 viewProjection{1.0f};
    math::mat4 invViewProjection{1.0f};
    math::vec3 eyePos{0.0f, 1.5f, 4.5f};
    math::vec2 projectionClipPlanes{}; // Actual sanitized near/far used below.
};

struct PackedCameraFraming {
    math::mat4 projection{1.0f};
    math::mat4 view{1.0f};
    math::mat4 viewProjection{1.0f};
    math::mat4 invViewProjection{1.0f};
    math::vec3 eyePos{0.0f, 1.5f, 4.5f};
    math::vec2 projectionClipPlanes{};
    ResolvedViewMatrices matrices{};

    PackedCameraFraming() = default;
    constexpr PackedCameraFraming(const ResolvedViewMatrices& m) noexcept
        : projection(m.projection), view(m.view),
          viewProjection(m.viewProjection), invViewProjection(m.invViewProjection),
          eyePos(m.eyePos), projectionClipPlanes(m.projectionClipPlanes),
          matrices(m) {}

    constexpr operator ResolvedViewMatrices() const noexcept {
        return ResolvedViewMatrices{
            projection, view, viewProjection, invViewProjection, eyePos, projectionClipPlanes
        };
    }
};

struct ViewPackerPolicy {
    bool volumetricLighting = false;
    bool volumetricClouds = false;
    float shadowFilterMode = 0.0f;
};

struct ViewPackerVolumetricInput {
    float strength = 0.0f;
    float heightFalloff = 0.0f;
    float distanceDensity = 0.0f;
    float baseHeight = 0.0f;
    math::vec3 tint{1.0f};
    float noiseAmplitude = 0.0f;
    float inScatterStrength = 0.0f;
    float phaseG = 0.0f;
};

// Direct-forward output stage inputs (ViewBlock.presentParams). Defaults are
// the identity stage: unit exposure, Linear curve, no dither.
struct ViewPackerPresentInput {
    float exposure = 1.0f;
    std::int32_t curveId = 0;
    float ditherAmplitude = 0.0f;
};

struct ViewPackerFrameInput {
    ResolvedViewMatrices matrices{};
    std::array<math::mat4, kNumShadowCascades> lightSpaceMatrices{
        math::mat4(1.0f), math::mat4(1.0f), math::mat4(1.0f)};
    std::array<math::mat4, kMaxShadowedLights> shadowLightMatrices{
        math::mat4(1.0f), math::mat4(1.0f), math::mat4(1.0f), math::mat4(1.0f)};
    math::vec3 cascadeSplits{0.0f};
    Weather weather{};
    math::vec3 firstDirToSun{0.0f, 1.0f, 0.0f};
    math::vec3 firstDirColor{0.0f};
    // Slice 78 — authored secondary directional fill (to-light direction and
    // radiance-premultiplied colour). `hasSecondDir == false` keeps Stage-1 on
    // its studio fill fallback (shadowAtlasParams.zw == 0).
    math::vec3 secondDirToLight{0.0f, 1.0f, 0.0f};
    math::vec3 secondDirColor{0.0f};
    bool hasSecondDir = false;
    float elapsedTime = 0.0f;
    math::vec2 currentJitter{0.0f};
    math::vec2 prevJitter{0.0f};
    math::mat4 prevViewProjection{1.0f};
    ViewPackerVolumetricInput volumetric{};
    ViewPackerPresentInput present{};
    float gustStrength = 1.0f;
    math::vec4 previousWindParams{0.0f};
    math::vec4 previousGustParams{0.0f};
};

[[nodiscard]] inline math::mat4 outOfFrustumLightSpaceMatrix() noexcept {
    math::mat4 m(0.0f);
    m[3][2] = 2.0f;
    m[3][3] = 1.0f;
    return m;
}

[[nodiscard]] inline float haltonSequenceValue(int index, int base) noexcept {
    if (base <= 1 || index <= 0) return 0.0f;
    float f = 1.0f;
    float r = 0.0f;
    while (index > 0) {
        f = f / static_cast<float>(base);
        r = r + f * static_cast<float>(index % base);
        index = index / base;
    }
    return r;
}

[[nodiscard]] inline math::vec2 computeHaltonJitter(
    std::uint32_t frameCount,
    std::uint32_t width,
    std::uint32_t height) noexcept {
    if (width == 0u || height == 0u) return math::vec2(0.0f);
    const int phase = static_cast<int>(frameCount % 8u);
    const float hx = haltonSequenceValue(phase + 1, 2) * 2.0f - 1.0f;
    const float hy = haltonSequenceValue(phase + 1, 3) * 2.0f - 1.0f;
    return math::vec2(
        hx / static_cast<float>(width),
        hy / static_cast<float>(height));
}

[[nodiscard]] inline bool isMat4Finite(const math::mat4& m) noexcept {
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
            if (!std::isfinite(m[col][row])) return false;
        }
    }
    return true;
}

[[nodiscard]] inline math::mat4 safeMat4Or(
    const math::mat4& m,
    const math::mat4& fallback = math::mat4(1.0f)) noexcept {
    return isMat4Finite(m) ? m : fallback;
}

[[nodiscard]] inline math::mat4 safeInverseMat4OrIdentity(
    const math::mat4& m) noexcept {
    if (!isMat4Finite(m)) return math::mat4(1.0f);
    const float det = glm::determinant(m);
    if (!std::isfinite(det) || std::abs(det) < kMinCameraMatrixDeterminant) {
        return math::mat4(1.0f);
    }
    const math::mat4 inv = glm::inverse(m);
    return isMat4Finite(inv) ? inv : math::mat4(1.0f);
}

[[nodiscard]] inline ResolvedViewMatrices resolveCameraViewMatrices(
    const CameraPose& cam,
    float aspect,
    math::vec2 jitter = math::vec2(0.0f)) noexcept {
    ResolvedViewMatrices out{};
    const float safeAspect =
        (std::isfinite(aspect) && aspect > kMinCameraAspect) ? aspect : 1.0f;
    const float safeFov = std::clamp(
        finiteOr(cam.fovYRad, 0.872665f),
        kMinCameraFovYRad,
        kMaxCameraFovYRad);
    const float safeNear = std::max(kMinCameraNearPlane, finiteOr(cam.znear, 0.1f));
    const float safeFar = std::max(
        safeNear + kMinCameraClipSeparation, finiteOr(cam.zfar, 100.0f));

    out.eyePos = finiteVec3Or(cam.eye, math::vec3(0.0f, 1.5f, 4.5f));
    math::vec3 safeTarget = finiteVec3Or(cam.target, math::vec3(0.0f));
    math::vec3 viewVec = safeTarget - out.eyePos;
    float viewLenSq = glm::dot(viewVec, viewVec);
    if (!(viewLenSq > kMinCameraViewLengthSquared)) {
        safeTarget = out.eyePos + math::vec3(0.0f, 0.0f, -1.0f);
        viewVec = math::vec3(0.0f, 0.0f, -1.0f);
        viewLenSq = 1.0f;
    }
    const math::vec3 viewDir = viewVec / std::sqrt(viewLenSq);

    math::vec3 safeUp = safeNormalizeLightVector(
        cam.up, math::vec3(0.0f, 1.0f, 0.0f));
    if (std::abs(glm::dot(viewDir, safeUp)) > 0.999f) {
        safeUp = (std::abs(viewDir.y) > 0.99f)
                     ? math::vec3(0.0f, 0.0f, 1.0f)
                     : math::vec3(0.0f, 1.0f, 0.0f);
    }

    out.projection = math::perspectiveVk(safeFov, safeAspect, safeNear, safeFar);
    out.projectionClipPlanes = {safeNear, safeFar};
    out.projection[2][0] += finiteOr(jitter.x, 0.0f);
    out.projection[2][1] += finiteOr(jitter.y, 0.0f);
    out.view = math::lookAt(out.eyePos, safeTarget, safeUp);
    out.viewProjection = safeMat4Or(out.projection * out.view);
    out.invViewProjection = safeInverseMat4OrIdentity(out.viewProjection);
    return out;
}

[[nodiscard]] inline ResolvedViewMatrices resolveCameraViewMatrices(
    const Camera& cam,
    float aspect,
    math::vec2 jitter = math::vec2(0.0f)) noexcept {
    return resolveCameraViewMatrices(
        CameraPose{cam.eye, cam.target, cam.up, cam.fovYRad, cam.znear, cam.zfar},
        aspect, jitter);
}

[[nodiscard]] inline PackedCameraFraming packCameraFraming(
    const CameraPose& cam,
    float aspect) noexcept {
    return PackedCameraFraming{resolveCameraViewMatrices(cam, aspect)};
}

[[nodiscard]] inline PackedCameraFraming packCameraFraming(
    const Camera& cam,
    float aspect) noexcept {
    return packCameraFraming(
        CameraPose{cam.eye, cam.target, cam.up, cam.fovYRad, cam.znear, cam.zfar},
        aspect);
}

[[nodiscard]] inline math::mat4 resolveCameraToWorldMatrix(
    const CameraPose& cam) noexcept {
    const math::vec3 eyePos =
        finiteVec3Or(cam.eye, math::vec3(0.0f, 1.5f, 4.5f));
    math::vec3 safeTarget = finiteVec3Or(cam.target, math::vec3(0.0f));
    math::vec3 viewVec = safeTarget - eyePos;
    float viewLenSq = glm::dot(viewVec, viewVec);
    if (!(viewLenSq > 1e-8f)) {
        safeTarget = eyePos + math::vec3(0.0f, 0.0f, -1.0f);
        viewVec = math::vec3(0.0f, 0.0f, -1.0f);
        viewLenSq = 1.0f;
    }
    const math::vec3 viewDir = viewVec / std::sqrt(viewLenSq);

    math::vec3 safeUp = safeNormalizeLightVector(
        cam.up, math::vec3(0.0f, 1.0f, 0.0f));
    if (std::abs(glm::dot(viewDir, safeUp)) > 0.999f) {
        safeUp = (std::abs(viewDir.y) > 0.99f)
                     ? math::vec3(0.0f, 0.0f, 1.0f)
                     : math::vec3(0.0f, 1.0f, 0.0f);
    }

    // Analytical SE(3) rigid-body inverse of lookAt(eyePos, safeTarget, safeUp):
    // transpose the orthonormal 3x3 view rotation block and place eyePos in the
    // translation column, avoiding perspectiveVk + 4x4 multiply + two 4x4
    // cofactor inversions when fitting shadow cascades.
    const math::mat4 view = math::lookAt(eyePos, safeTarget, safeUp);
    math::mat4 invView(glm::transpose(math::mat3(view)));
    invView[3] = math::vec4(eyePos, 1.0f);
    return safeMat4Or(invView);
}

[[nodiscard]] inline math::mat4 resolveCameraToWorldMatrix(
    const Camera& cam) noexcept {
    return resolveCameraToWorldMatrix(
        CameraPose{cam.eye, cam.target, cam.up, cam.fovYRad, cam.znear, cam.zfar});
}

[[nodiscard]] inline ResolvedViewMatrices resolveXrPoseViewMatrices(
    const float fov[4],
    const float orientation[4],
    const float position[3],
    float znear,
    float zfar,
    math::vec2 jitter = math::vec2(0.0f)) noexcept {
    ResolvedViewMatrices out{};
    const float safeNear = std::max(1e-4f, finiteOr(znear, 0.1f));
    const float safeFar = std::max(
        safeNear + 1e-2f, finiteOr(zfar, 100.0f));

    const float angleL = finiteOr(fov[0], -0.785398f);
    out.projectionClipPlanes = {safeNear, safeFar};
    const float angleR = finiteOr(fov[1],  0.785398f);
    const float angleU = finiteOr(fov[2],  0.785398f);
    const float angleD = finiteOr(fov[3], -0.785398f);

    if (std::abs(angleR - angleL) > 1e-4f && std::abs(angleU - angleD) > 1e-4f) {
        out.projection = math::perspectiveVkOffCenter(
            angleL, angleR, angleU, angleD, safeNear, safeFar);
    } else {
        out.projection = math::perspectiveVk(0.872665f, 1.0f, safeNear, safeFar);
    }
    out.projection[2][0] += finiteOr(jitter.x, 0.0f);
    out.projection[2][1] += finiteOr(jitter.y, 0.0f);

    out.eyePos = finiteVec3Or(
        math::vec3(position[0], position[1], position[2]),
        math::vec3(0.0f));

    math::quat q(
        finiteOr(orientation[3], 1.0f),
        finiteOr(orientation[0], 0.0f),
        finiteOr(orientation[1], 0.0f),
        finiteOr(orientation[2], 0.0f));
    const float qLenSq = q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z;
    if (qLenSq > 1e-8f && std::isfinite(qLenSq)) {
        q = q / std::sqrt(qLenSq);
    } else {
        q = math::quat(1.0f, 0.0f, 0.0f, 0.0f);
    }

    // Analytical SE(3) rigid-body inverse: for T(p) * R(q), the exact view
    // matrix is [ R^T | -R^T * p ], avoiding general 4x4 cofactor inversion
    // and improving floating-point orthogonality on XR head-pose inputs.
    const math::mat3 rotTransposed = glm::transpose(glm::mat3_cast(q));
    const math::vec3 transInv = -(rotTransposed * out.eyePos);
    math::mat4 viewMat(rotTransposed);
    viewMat[3] = math::vec4(transInv, 1.0f);
    out.view = safeMat4Or(viewMat);
    out.viewProjection = safeMat4Or(out.projection * out.view);
    out.invViewProjection = safeInverseMat4OrIdentity(out.viewProjection);
    return out;
}

[[nodiscard]] inline Camera resolveXrPoseShadowCamera(
    const Camera& baseCam,
    const float fov[4],
    const float orientation[4],
    const float position[3],
    float fallbackAspect = 1.0f,
    float* outEffectiveAspect = nullptr) noexcept {
    Camera out = baseCam;
    out.eye = finiteVec3Or(
        math::vec3(position[0], position[1], position[2]),
        baseCam.eye);

    math::quat q(
        finiteOr(orientation[3], 1.0f),
        finiteOr(orientation[0], 0.0f),
        finiteOr(orientation[1], 0.0f),
        finiteOr(orientation[2], 0.0f));
    const float qLenSq = q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z;
    if (qLenSq > 1e-8f && std::isfinite(qLenSq)) {
        q = q / std::sqrt(qLenSq);
    } else {
        q = math::quat(1.0f, 0.0f, 0.0f, 0.0f);
    }

    const math::vec3 fwd = safeNormalizeLightVector(
        q * math::vec3(0.0f, 0.0f, -1.0f),
        math::vec3(0.0f, 0.0f, -1.0f));
    const math::vec3 up = safeNormalizeLightVector(
        q * math::vec3(0.0f, 1.0f, 0.0f),
        math::vec3(0.0f, 1.0f, 0.0f));
    out.target = out.eye + fwd;
    out.up     = up;

    const float angleL = std::clamp(
        std::abs(finiteOr(fov[0], -0.785398f)),
        math::radians(0.5f),
        math::radians(89.5f));
    const float angleR = std::clamp(
        std::abs(finiteOr(fov[1],  0.785398f)),
        math::radians(0.5f),
        math::radians(89.5f));
    const float angleU = std::clamp(
        std::abs(finiteOr(fov[2],  0.785398f)),
        math::radians(0.5f),
        math::radians(89.5f));
    const float angleD = std::clamp(
        std::abs(finiteOr(fov[3], -0.785398f)),
        math::radians(0.5f),
        math::radians(89.5f));
    const float halfFovX = std::max(angleL, angleR);
    const float halfFovY = std::max(angleU, angleD);
    if (halfFovY > 1e-4f) {
        out.fovYRad = std::clamp(
            2.0f * halfFovY,
            math::radians(1.0f),
            math::radians(179.0f));
    }
    if (outEffectiveAspect != nullptr) {
        const float safeFallback =
            (std::isfinite(fallbackAspect) && fallbackAspect > 1e-3f)
                ? fallbackAspect
                : 1.0f;
        const float tanY = std::tan(0.5f * out.fovYRad);
        const float tanX = std::tan(halfFovX);
        const float fovAspect =
            (tanY > 1e-4f && std::isfinite(tanX) && std::isfinite(tanY))
                ? (tanX / tanY)
                : safeFallback;
        *outEffectiveAspect = std::clamp(
            std::max(safeFallback, fovAspect), 0.1f, 8.0f);
    }
    return out;
}

// Resolves a conservative stereo-enclosing shadow camera for OpenXR dual-eye
// rendering: centers the shadow frustum at the cyclopean midpoint between left
// and right eyes, averages the eye orientations (with hemisphere sign
// alignment), takes the outer envelope of both eyes' asymmetric FOV angles,
// and widens `outEffectiveAspect` by the stereo IPD baseline margin at `znear`
// so a single shared 3-cascade shadow pass covers both eyes without right-edge
// or wide-FOV shadow clipping.
[[nodiscard]] inline Camera resolveXrStereoShadowCamera(
    const Camera& baseCam,
    const float leftFov[4],
    const float leftOrientation[4],
    const float leftPosition[3],
    const float rightFov[4],
    const float rightOrientation[4],
    const float rightPosition[3],
    float fallbackAspect = 1.0f,
    float* outEffectiveAspect = nullptr) noexcept {
    float leftAspect = fallbackAspect;
    const Camera leftCam = resolveXrPoseShadowCamera(
        baseCam, leftFov, leftOrientation, leftPosition,
        fallbackAspect, &leftAspect);
    float rightAspect = fallbackAspect;
    const Camera rightCam = resolveXrPoseShadowCamera(
        baseCam, rightFov, rightOrientation, rightPosition,
        fallbackAspect, &rightAspect);

    Camera out = leftCam;
    out.eye = 0.5f * (leftCam.eye + rightCam.eye);

    const math::vec3 leftFwd = leftCam.target - leftCam.eye;
    const math::vec3 rightFwd = rightCam.target - rightCam.eye;
    const math::vec3 avgFwd = safeNormalizeLightVector(
        leftFwd + rightFwd, leftFwd);
    const math::vec3 avgUp = safeNormalizeLightVector(
        leftCam.up + rightCam.up, leftCam.up);
    out.target = out.eye + avgFwd;
    out.up = avgUp;
    out.fovYRad = std::max(leftCam.fovYRad, rightCam.fovYRad);

    if (outEffectiveAspect != nullptr) {
        const float baseAspect = std::max(leftAspect, rightAspect);
        const float baseline = glm::length(rightCam.eye - leftCam.eye);
        const float safeNear = std::max(finiteOr(baseCam.znear, 0.1f), 0.05f);
        const float tanY = std::max(std::tan(0.5f * out.fovYRad), 1e-3f);
        // Half-baseline horizontal offset at the near plane expressed as an
        // equivalent horizontal tangent margin so every cascade slice encloses
        // both eyes' frustum corners.
        const float baselineAspectMargin =
            (std::isfinite(baseline) && baseline > 0.0f)
                ? ((0.5f * baseline) / (safeNear * tanY))
                : 0.0f;
        *outEffectiveAspect = std::clamp(
            baseAspect + baselineAspectMargin, 0.1f, 8.0f);
    }
    return out;
}

// ── Slice 78: Stage-1 authored secondary directional fill encoding ─────────
// Stage-1 (`MGFX_MESH_LIGHTING_STAGE == 1`) has no light clusters and must
// not walk the LightsBlock SSBO per fragment. The authored fill therefore
// rides in the two previously reserved `shadowAtlasParams.zw` floats without
// growing the ViewBlock. Both payloads are non-negative integers
// <= 2^24, which fp32 represents exactly, so decode with floor() is bit-exact
// on every GPU (no bit-casts, no NaN/denormal patterns).
//   z = octU12 * 4096 + octV12        (octahedral to-light direction)
//   w = 1 + r8 * 65536 + g8 * 256 + b8 (rgb / kStage1FillRadianceScale);
//       w == 0 => no authored fill, shader keeps its studio fallback.
inline constexpr float kStage1FillRadianceScale = 4.0f;
inline constexpr float kStage1FillOctQuantMax = 4095.0f;

[[nodiscard]] inline math::vec2 octEncodeUnitVector(math::vec3 n) noexcept {
    const float l1 = std::abs(n.x) + std::abs(n.y) + std::abs(n.z);
    if (!(l1 > 1e-8f) || !std::isfinite(l1)) return math::vec2(0.5f, 1.0f); // +Y
    math::vec2 p(n.x / l1, n.y / l1);
    if (n.z < 0.0f) {
        const math::vec2 folded(
            (1.0f - std::abs(p.y)) * (p.x >= 0.0f ? 1.0f : -1.0f),
            (1.0f - std::abs(p.x)) * (p.y >= 0.0f ? 1.0f : -1.0f));
        p = folded;
    }
    return math::vec2(
        std::clamp(p.x * 0.5f + 0.5f, 0.0f, 1.0f),
        std::clamp(p.y * 0.5f + 0.5f, 0.0f, 1.0f));
}

[[nodiscard]] inline float packStage1FillDirection(math::vec3 dirToLight) noexcept {
    const math::vec3 n = safeNormalizeLightVector(dirToLight, math::vec3(0.0f, 1.0f, 0.0f));
    const math::vec2 uv = octEncodeUnitVector(n);
    const float qu = std::round(uv.x * kStage1FillOctQuantMax);
    const float qv = std::round(uv.y * kStage1FillOctQuantMax);
    return qu * 4096.0f + qv;
}

[[nodiscard]] inline float packStage1FillColor(math::vec3 preMultipliedColor) noexcept {
    const math::vec3 c = finiteVec3Or(preMultipliedColor, math::vec3(0.0f));
    const auto q = [](float v) noexcept {
        return std::round(std::clamp(v / kStage1FillRadianceScale, 0.0f, 1.0f) * 255.0f);
    };
    return 1.0f + q(c.x) * 65536.0f + q(c.y) * 256.0f + q(c.z);
}

// Host mirror of mesh.frag `decodeStage1FillDirection` (tests + tooling).
[[nodiscard]] inline math::vec3 unpackStage1FillDirection(float packed) noexcept {
    const float safe = std::clamp(finiteOr(packed, 0.0f), 0.0f, 16777215.0f);
    const float hi = std::floor(safe * (1.0f / 4096.0f));
    const float lo = safe - hi * 4096.0f;
    const math::vec2 p(hi * (2.0f / kStage1FillOctQuantMax) - 1.0f,
                       lo * (2.0f / kStage1FillOctQuantMax) - 1.0f);
    math::vec3 n(p.x, p.y, 1.0f - std::abs(p.x) - std::abs(p.y));
    const float t = std::max(-n.z, 0.0f);
    n.x += (n.x >= 0.0f) ? -t : t;
    n.y += (n.y >= 0.0f) ? -t : t;
    return safeNormalizeLightVector(n, math::vec3(0.0f, 1.0f, 0.0f));
}

// Host mirror of mesh.frag `decodeStage1FillColor` (tests + tooling).
[[nodiscard]] inline math::vec3 unpackStage1FillColor(float packed) noexcept {
    float v = std::clamp(finiteOr(packed, 0.0f) - 1.0f, 0.0f, 16777215.0f);
    const float r = std::floor(v * (1.0f / 65536.0f));
    v -= r * 65536.0f;
    const float g = std::floor(v * (1.0f / 256.0f));
    const float b = v - g * 256.0f;
    return math::vec3(r, g, b) * (kStage1FillRadianceScale / 255.0f);
}

[[nodiscard]] inline ViewBlock packViewUniformBlock(
    const ViewPackerPolicy& policy,
    const ViewPackerFrameInput& input) noexcept {
    ViewBlock vb{};
    vb.viewProjection = safeMat4Or(input.matrices.viewProjection);
    vb.invViewProjection = safeMat4Or(
        input.matrices.invViewProjection,
        safeInverseMat4OrIdentity(vb.viewProjection));

    for (std::uint32_t i = 0; i < kNumShadowCascades; ++i) {
        vb.lightSpaceMatrices[i] = safeMat4Or(
            input.lightSpaceMatrices[i], outOfFrustumLightSpaceMatrix());
    }
    for (std::uint32_t i = 0; i < kMaxShadowedLights; ++i) {
        vb.shadowLightMatrices[i] = safeMat4Or(input.shadowLightMatrices[i]);
    }

    const math::vec3 safeSplits = finiteVec3Or(
        input.cascadeSplits, math::vec3(0.0f));
    vb.cascadeSplits = math::vec4(safeSplits, 0.0f);
    vb.eyePosWorld = math::vec4(
        finiteVec3Or(input.matrices.eyePos, math::vec3(0.0f)), 1.0f);
    vb.shadowAtlasParams = math::vec4(
        0.5f, finiteOr(policy.shadowFilterMode, 0.0f),
        input.hasSecondDir ? packStage1FillDirection(input.secondDirToLight) : 0.0f,
        input.hasSecondDir ? packStage1FillColor(input.secondDirColor) : 0.0f);

    const float volStrength = policy.volumetricLighting
        ? finiteNonNegativeOr(input.volumetric.strength, 0.0f)
        : 0.0f;
    vb.volParams = math::vec4(
        volStrength,
        finiteNonNegativeOr(input.volumetric.heightFalloff, 0.0f),
        finiteNonNegativeOr(input.volumetric.distanceDensity, 0.0f),
        finiteOr(input.volumetric.baseHeight, 0.0f));

    const float volNoise = policy.volumetricLighting
        ? finiteNonNegativeOr(input.volumetric.noiseAmplitude, 0.0f)
        : 0.0f;
    vb.volTint = math::vec4(
        finiteVec3Or(input.volumetric.tint, math::vec3(1.0f)),
        volNoise);

    const math::vec3 safeSunDir = safeNormalizeLightVector(
        input.firstDirToSun, math::vec3(0.0f, 1.0f, 0.0f));
    const float safePhaseG = std::clamp(
        finiteOr(input.volumetric.phaseG, 0.0f), -0.99f, 0.99f);
    vb.sunDirParam = math::vec4(safeSunDir, safePhaseG);

    const float scatterW = policy.volumetricLighting
        ? finiteNonNegativeOr(input.volumetric.inScatterStrength, 0.0f)
        : 0.0f;
    vb.sunColorScatter = math::vec4(
        finiteVec3Or(input.firstDirColor, math::vec3(0.0f)),
        scatterW);

    const float cloudCoverage = policy.volumetricClouds
        ? std::clamp(finiteOr(input.weather.cloudCoverage, 0.0f), 0.0f, 1.0f)
        : 0.0f;
    vb.weatherParams = math::vec4(
        std::clamp(finiteOr(input.weather.wetness, 0.0f), 0.0f, 1.0f),
        std::clamp(finiteOr(input.weather.rainIntensity, 0.0f), 0.0f, 1.0f),
        std::clamp(finiteOr(input.weather.snowIntensity, 0.0f), 0.0f, 1.0f),
        cloudCoverage);

    const math::vec3 safeWindDir = finiteVec3Or(
        input.weather.windDir, math::vec3(1.0f, 0.0f, 0.0f));
    const float safeWindSpeed = std::min(
        finiteNonNegativeOr(input.weather.windSpeed, 0.0f),
        math::kMaxAdmittedWindSpeed);
    // Finite float components can overflow both the float product and length.
    // Their products and squared length fit in double, even at the float limits.
    const glm::dvec3 windCandidate =
        glm::dvec3(safeWindDir) * static_cast<double>(safeWindSpeed);
    const double windLengthSquared = glm::dot(windCandidate, windCandidate);
    const double windCap = math::kMaxAdmittedWindSpeed;
    // Include the double dot-product rounding boundary: an exact length just
    // above the cap must not round down into the uncapped path.
    const bool atWindCap = windLengthSquared >= windCap * windCap *
        (1.0 - 8.0 * std::numeric_limits<double>::epsilon());
    const double windScale = atWindCap
        ? windCap / std::sqrt(windLengthSquared)
        : 1.0;
    math::vec3 windVec(windCandidate * windScale);
    if (atWindCap) {
        // Nearest float conversion can round a normalized vector outside the
        // CPU displacement envelope. One inward float step per component covers
        // conversion and the much smaller double normalization error.
        for (int axis = 0; axis < 3; ++axis) {
            windVec[axis] = std::nextafter(windVec[axis], 0.0f);
        }
    }
    vb.windParams = math::vec4(
        windVec,
        finiteOr(input.elapsedTime, 0.0f));

    vb.prevViewProjection = safeMat4Or(
        input.prevViewProjection, vb.viewProjection);
    const math::vec2 safeCurrJitter = finiteVec2Or(
        input.currentJitter, math::vec2(0.0f));
    const math::vec2 safePrevJitter = finiteVec2Or(
        input.prevJitter, math::vec2(0.0f));
    vb.jitterParams = math::vec4(
        safeCurrJitter.x, safeCurrJitter.y,
        safePrevJitter.x, safePrevJitter.y);
    vb.presentParams = math::vec4(
        std::max(finiteOr(input.present.exposure, 1.0f), 0.0f),
        static_cast<float>(std::clamp(input.present.curveId, 0, kTonemapCurveCount - 1)),
        std::max(finiteOr(input.present.ditherAmplitude, 0.0f), 0.0f),
        0.0f);
    vb.gustParams = math::vec4(
        std::clamp(finiteOr(input.gustStrength, 1.0f), 0.0f, 1.0f),
        0.0f, 0.0f, 0.0f);
    vb.previousWindParams = math::vec4(
        finiteVec3Or(math::vec3(input.previousWindParams), math::vec3(0.0f)),
        finiteOr(input.previousWindParams.w, 0.0f));
    vb.previousGustParams = math::vec4(
        std::clamp(finiteOr(input.previousGustParams.x, 0.0f), 0.0f, 1.0f),
        0.0f, 0.0f, 0.0f);

    // Precompute Stage-1 studio directional Key + Fill once per view on CPU
    // (bit-identical to shader decodeStage1FillDirection/Color, eliminating
    // per-fragment inversesqrt + 5x floor + octahedral unpack across stereo MSAA).
    const math::vec3 stage1RawKeyCol = math::vec3(vb.sunColorScatter);
    const math::vec3 stage1KeyCol =
        (glm::dot(stage1RawKeyCol, stage1RawKeyCol) > 0.0001f)
            ? glm::clamp(stage1RawKeyCol, math::vec3(0.0f), math::vec3(4.5f))
            : math::vec3(2.2f, 2.112f, 1.936f);
    const math::vec3 stage1FillDir = (vb.shadowAtlasParams.w >= 0.5f)
        ? unpackStage1FillDirection(vb.shadowAtlasParams.z)
        : math::vec3(-0.49902629f, 0.43664800f, -0.74853943f);
    const math::vec3 stage1FillCol = (vb.shadowAtlasParams.w >= 0.5f)
        ? unpackStage1FillColor(vb.shadowAtlasParams.w)
        : math::vec3(0.396f, 0.4608f, 0.6192f);
    vb.stage1KeyDirValid = math::vec4(safeSunDir, 1.0f);
    vb.stage1KeyColor    = math::vec4(stage1KeyCol, 0.0f);
    vb.stage1FillDir     = math::vec4(stage1FillDir, 0.0f);
    vb.stage1FillColor   = math::vec4(stage1FillCol, 0.0f);
    vb.rightViewProjection    = vb.viewProjection;
    vb.rightInvViewProjection = vb.invViewProjection;
    vb.rightEyePosWorld       = vb.eyePosWorld;
    return vb;
}

}  // namespace mgfx::pbr
