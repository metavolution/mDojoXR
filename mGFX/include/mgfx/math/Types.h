#pragma once
//
// mgfx/math/Types.h — GLM type aliases for the mgfx::math namespace
//
// We don't roll our own vector/matrix/quaternion primitives. GLM has spent
// twenty years getting them right (SIMD-friendly layout, swizzle masks,
// constexpr where it matters, and parity with GLSL semantics).
//
// What lives in mgfx::math is:
//   * thin aliases so we don't have to type `glm::` everywhere,
//   * domain helpers that GLM can't know about: TBN frame construction,
//     Vulkan-canonical projection (Y-flip, reverse-Z), Hammersley/GGX
//     importance sampling, sRGB↔linear conversion.
//
// ─────────────────────────────────────────────────────────────────────────────
// MENTAL MODEL — what each primitive *is* geometrically
// ─────────────────────────────────────────────────────────────────────────────
//
//   vec2  — point or direction in 2D (UVs, screen-space pixels, NDC corners)
//   vec3  — point or direction in 3D (positions, normals, colors, light dirs)
//   vec4  — homogeneous point in 3D (xyz + w; w=1 → point, w=0 → direction;
//           also used for color + alpha or for packed metadata)
//   mat3  — linear map in 3D (rotation, scale, shear; no translation)
//   mat4  — affine/projective map in 3D (rotation + translation + projection;
//           it's a 4×4 because translation needs an extra column to live)
//   quat  — rotation in 3D, encoded as a 4-tuple (xyz axis × sin(θ/2), w=cos(θ/2));
//           composes by multiplication, blends smoothly via slerp,
//           and never gimbal-locks like Euler angles
//
// GLM follows column-major matrix layout (same as GLSL). A `mat4 M` is laid
// out in memory as four sequential vec4 columns: M[0], M[1], M[2], M[3].
// This means `M * v` means "transform v by M". Matrix multiplication is
// "apply rightmost first": `Proj * View * Model * vertex` reads right-to-left
// as model→world→view→clip.
//
// We force GLM into Vulkan-friendly conventions in CMakeLists.txt:
//   GLM_FORCE_DEPTH_ZERO_TO_ONE   — clip space z ∈ [0, 1] (not GL's [-1, 1])
//   GLM_FORCE_RADIANS             — angles in radians, never degrees
//
// ─────────────────────────────────────────────────────────────────────────────
//
// References:
//   GLM manual                  — https://github.com/g-truc/glm/blob/master/manual.md
//   3D Math Primer (Dunn/Parberry), ch. 4–5 — matrices, quaternions
//   Real-Time Rendering 4e, §4   — transforms
//
#include <cstddef>
#include <cstdint>

#include <glm/glm.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/quaternion_float.hpp>
#include <glm/ext/quaternion_geometric.hpp>
#include <glm/ext/quaternion_transform.hpp>
#include <glm/ext/quaternion_trigonometric.hpp>
#ifndef GLM_ENABLE_EXPERIMENTAL
#define GLM_ENABLE_EXPERIMENTAL
#endif
#include <glm/gtx/quaternion.hpp>
#include <glm/gtx/norm.hpp>

namespace mgfx::math {

// ─── Float vectors ──────────────────────────────────────────────────────────
using vec2 = glm::vec2;
using vec3 = glm::vec3;
using vec4 = glm::vec4;

// ─── Integer vectors (sizes, pixel indices, etc.) ───────────────────────────
using ivec2 = glm::ivec2;
using ivec3 = glm::ivec3;
using ivec4 = glm::ivec4;

using uvec2 = glm::uvec2;
using uvec3 = glm::uvec3;
using uvec4 = glm::uvec4;

// ─── Matrices (column-major; GLSL-compatible layout) ────────────────────────
using mat3 = glm::mat3;
using mat4 = glm::mat4;

// ─── Quaternion ─────────────────────────────────────────────────────────────
//
// GLM's quat constructor takes (w, x, y, z) — the scalar comes first. Watch
// out: this is the opposite order of the (x, y, z, w) layout in memory.
using quat = glm::quat;

// ─── Convenience scalar epsilons ────────────────────────────────────────────
//
// "Effectively zero" thresholds. We pick values that are loose enough to
// survive the float quantization we get from packing into UBOs and tight
// enough to actually flag bad data.
inline constexpr float kEpsilon          = 1.0e-6f;   // generic small-but-nonzero
inline constexpr float kEpsilonNormalize = 1.0e-12f;  // length² guard before division
inline constexpr float kPi               = 3.14159265358979323846f;
inline constexpr float kTwoPi            = 2.0f * kPi;
inline constexpr float kHalfPi           = 0.5f * kPi;
inline constexpr float kInvPi            = 1.0f / kPi;

// ─── Angle conversions ─────────────────────────────────────────────────────
// GLM_FORCE_RADIANS makes radians the universal currency. These helpers
// exist mostly so user code reads as `math::radians(50.0f)` rather than
// reaching for the glm namespace directly.
constexpr float radians(float degrees) noexcept { return degrees * (kPi / 180.0f); }
constexpr float degrees(float radians) noexcept { return radians * (180.0f / kPi); }

// ─── Saturate (clamp to [0,1]) — used everywhere in shaders/host BRDF ──────
constexpr float saturate(float x) {
    return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x);
}
constexpr vec3 saturate(const vec3& v) {
    return vec3(saturate(v.x), saturate(v.y), saturate(v.z));
}
constexpr vec4 saturate(const vec4& v) {
    return vec4(saturate(v.x), saturate(v.y), saturate(v.z), saturate(v.w));
}

// ─── Geometric Volumes ──────────────────────────────────────────────────────
struct BoundingSphere {
    vec3 center;
    float radius;
};

}  // namespace mgfx::math
