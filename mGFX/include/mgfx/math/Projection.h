#pragma once
//
// mgfx/math/Projection.h — Vulkan-canonical projection matrices
//
// ─────────────────────────────────────────────────────────────────────────────
// MENTAL MODEL — why projection is messier than it looks
// ─────────────────────────────────────────────────────────────────────────────
//
// A projection matrix maps view-space coordinates (camera-relative) into
// **clip space** — the cube that the GPU uses for rasterization. Clip space
// has API-specific conventions:
//
//                       OpenGL / D3D12       Vulkan
//   x range            [-1, +1]              [-1, +1]
//   y range            [-1, +1] (up=+Y)      [-1, +1] (up=-Y!)
//   z range            [-1, +1]              [ 0, +1]
//
// Two consequences for us:
//
//   1. **Y is flipped in Vulkan.** A vertex shader that outputs (0, 1, 0, 1)
//      in clip space lands at the *bottom* of the screen, not the top.
//      Either flip Y in the projection matrix or in the viewport. We pick
//      the projection matrix as the single source of truth and never undo
//      it elsewhere — see project_vulkan_y_flip_canonical_2026-04-21 in the
//      original engine for the lessons-learned trail of bugs caused by
//      ad-hoc re-flips.
//
//   2. **Z is [0, 1] in Vulkan**, which makes "reverse-Z" trivial: just
//      swap near/far in the projection. Reverse-Z dedicates the floating-
//      point precision budget to *near* objects (where it's needed) instead
//      of *far* objects (where 1/z is asymptotically zero anyway). It's a
//      free precision win on every modern engine.
//
// We force GLM into Vulkan-friendly conventions in CMakeLists.txt
// (GLM_FORCE_DEPTH_ZERO_TO_ONE), so glm::perspective already emits z in
// [0, 1]. We still have to do the Y-flip ourselves.
//
// Front-face winding interaction
// ──────────────────────────────
// Vulkan determines facing from signed framebuffer area, after viewport
// transformation. For our outward-CCW geometry, Y-flipped projection and
// positive-height viewport, use VK_FRONT_FACE_COUNTER_CLOCKWISE (the named
// vk::kProjectedFrontFace policy). Do not infer framebuffer facing from the
// clip-space Y flip alone. The native raster-facing contract checks desktop,
// asymmetric XR and shadow projections. Reflected models reverse winding and
// require a separate instance/draw policy.
//
// ─────────────────────────────────────────────────────────────────────────────
//
// References:
//   "Reversed-Z in OpenGL"        — Tom Forsyth, 2007
//   "Depth Precision Visualized" — Nathan Reed, 2015
//   Vulkan spec §24.3 (clip space)
//
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>

#include "Types.h"

namespace mgfx::math {

// Standard perspective projection for Vulkan: depth ∈ [0, 1], Y-flipped.
//
// fovY:        full vertical field of view in radians
// aspect:      width / height
// zNear/zFar:  positive distances from camera (in the same units as world)
inline mat4 perspectiveVk(float fovY, float aspect, float zNear, float zFar) {
    mat4 P = glm::perspective(fovY, aspect, zNear, zFar);
    // Vulkan Y-flip: invert the y row so a +Y world-up direction lands at
    // the top of the screen. Multiplying P[1][1] by -1 (in column-major
    // GLM, that's the y-component of the second column).
    P[1][1] *= -1.0f;
    return P;
}

// Reverse-Z perspective: swap zNear/zFar so the depth budget is dedicated
// to near surfaces. Pair with depth-clear value 0.0 and depth-test
// VK_COMPARE_OP_GREATER_OR_EQUAL. The Y-flip stays the same.
inline mat4 perspectiveVkReverseZ(float fovY, float aspect, float zNear, float zFar) {
    mat4 P = glm::perspective(fovY, aspect, zFar, zNear);  // swap!
    P[1][1] *= -1.0f;
    return P;
}

// Off-center perspective. This is the form OpenXR hands us per-eye: the
// frustum isn't symmetric around the view axis because each eye sees a
// slightly different cone of the world. Matches the original engine's
// `buildProjectionFromXrView`.
//
// The four arguments correspond directly to the fields of OpenXR's
// `XrFovf` struct (in radians, signed: angleLeft is negative, angleRight
// positive, angleUp positive, angleDown negative). The X/Y rows are
// derived from a `glFrustum`-style construction with `(l,r,b,t) =
// (tanL, tanR, tanD, tanU) * zNear`; the explicit form below skips the
// near-plane multiply since it cancels in the `2/(r-l)` ratio.
//
// Z mapping: forward [0, 1], same convention as `perspectiveVk`. Pair
// with `perspectiveVkOffCenterReverseZ` below when reverse-Z is wanted.
inline mat4 perspectiveVkOffCenter(float angleLeft, float angleRight,
                                    float angleUp,   float angleDown,
                                    float zNear, float zFar) {
    const float tanL = std::tan(angleLeft);
    const float tanR = std::tan(angleRight);
    const float tanU = std::tan(angleUp);
    const float tanD = std::tan(angleDown);

    const float invW = 1.0f / (tanR - tanL);
    const float invH = 1.0f / (tanU - tanD);
    const float invD = 1.0f / (zFar - zNear);

    mat4 P(0.0f);
    P[0][0] =  2.0f * invW;
    P[1][1] = -2.0f * invH;                  // Vulkan Y-flip baked in
    P[2][0] =  (tanR + tanL) * invW;
    P[2][1] = -(tanU + tanD) * invH;         // flip the entire Y row, including offset
    P[2][2] = -zFar * invD;
    P[2][3] = -1.0f;
    P[3][2] = -(zFar * zNear) * invD;
    return P;
}

// Off-center reverse-Z perspective. Same X/Y construction as
// `perspectiveVkOffCenter`; Z rows derived by swapping zNear ↔ zFar in
// the forward formula (equivalent to `perspectiveVkReverseZ` for the
// symmetric case). Maps zNear → ndc_z=1 and zFar → ndc_z=0; pair with
// depth-clear value 0.0 and `VK_COMPARE_OP_GREATER_OR_EQUAL`. This is
// the variant XR + reverse-Z engines use.
inline mat4 perspectiveVkOffCenterReverseZ(float angleLeft, float angleRight,
                                            float angleUp,   float angleDown,
                                            float zNear, float zFar) {
    const float tanL = std::tan(angleLeft);
    const float tanR = std::tan(angleRight);
    const float tanU = std::tan(angleUp);
    const float tanD = std::tan(angleDown);

    const float invW = 1.0f / (tanR - tanL);
    const float invH = 1.0f / (tanU - tanD);
    const float invD = 1.0f / (zFar - zNear);

    mat4 P(0.0f);
    P[0][0] =  2.0f * invW;
    P[1][1] = -2.0f * invH;                  // Vulkan Y-flip baked in
    P[2][0] =  (tanR + tanL) * invW;
    P[2][1] = -(tanU + tanD) * invH;
    P[2][2] =  zNear * invD;                 // reverse-Z: near → 1, far → 0
    P[2][3] = -1.0f;
    P[3][2] =  (zFar * zNear) * invD;
    return P;
}

// Right-handed lookAt. Standard Z-back, Y-up, X-right convention. Builds the
// view matrix that takes world → camera space.
inline mat4 lookAt(const vec3& eye, const vec3& center, const vec3& up) {
    return glm::lookAt(eye, center, up);
}

// Orthographic projection for Vulkan. Used by shadow-map cascades, screen-
// space text overlays, and any 2D pass that wants pixel-mapped UVs.
inline mat4 orthoVk(float left, float right, float bottom, float top,
                    float zNear, float zFar) {
    mat4 P = glm::ortho(left, right, bottom, top, zNear, zFar);
    P[1][1] *= -1.0f;
    return P;
}

}  // namespace mgfx::math
