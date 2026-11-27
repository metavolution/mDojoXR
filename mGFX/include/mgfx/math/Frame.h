#pragma once
//
// mgfx/math/Frame.h — orthonormal tangent-space frame (TBN)
//
// ─────────────────────────────────────────────────────────────────────────────
// MENTAL MODEL — what a TBN frame is and why we need one
// ─────────────────────────────────────────────────────────────────────────────
//
// A normal map encodes per-texel surface perturbations in **tangent space**:
// a local 3D coordinate system glued to the surface where:
//
//     T (tangent)    = "U direction" along the texture (x in tangent space)
//     B (bitangent)  = "V direction" along the texture (y in tangent space)
//     N (normal)     = "outward direction" of the surface (z in tangent space)
//
// To use the perturbed normal in world-space lighting math we multiply by
// the matrix [T | B | N], which rotates a tangent-space vector into world
// space. That matrix is the TBN.
//
// We don't authoritatively *compute* T and B at runtime — meshes ship with
// per-vertex tangents from the asset pipeline (glTF MIKKTSPACE-generated,
// USD primvars). What we do is:
//
//   1. **Re-orthogonalize** T against N because vertex interpolation can
//      drift them off-perpendicular. Gram-Schmidt: T' = normalize(T - (T·N)N).
//   2. **Compute B** from the per-vertex handedness sign w (glTF tangent.w
//      ∈ {-1, +1}): B = w · cross(N, T'). Authored handedness encodes
//      whether U,V form a right- or left-handed pair on the texture, which
//      flips for mirror-symmetric UV layouts.
//
// Step 2 saves 3 floats per vertex compared to shipping B explicitly, and
// keeps T,B,N orthonormal even when the asset has mirrored UV islands.
//
// ─────────────────────────────────────────────────────────────────────────────
//
// References:
//   glTF 2.0 spec, §3.7.2.1 (tangent.w handedness)
//   "Mikkelsen tangent space"  — Morten Mikkelsen, 2008
//   Real-Time Rendering 4e, §9.3 (BRDFs in tangent space)
//
#include <glm/geometric.hpp>

#include "Types.h"

namespace mgfx::math {

struct TBNFrame {
    vec3 T;  // tangent
    vec3 B;  // bitangent
    vec3 N;  // normal

    // Build the world-space rotation matrix that maps tangent-space
    // perturbations into world space. Convention: columns are T, B, N — so
    // multiplying `tbn * vec3(0,0,1)` reproduces the world-space normal.
    mat3 toMatrix() const { return mat3(T, B, N); }
};

// Build an orthonormal TBN frame from interpolated vertex normal + tangent.
// `handedness` is glTF tangent.w ∈ {-1, +1}; pass +1 if your asset doesn't
// store one. Returns a frame whose T, B, N are mutually perpendicular and
// unit length even if the inputs aren't perfectly so.
inline TBNFrame buildTBN(const vec3& nIn, const vec3& tIn, float handedness) {
    const vec3 N = glm::normalize(nIn);

    // Gram-Schmidt: project T onto the plane perpendicular to N.
    // T - (T·N)N is the component of T orthogonal to N.
    vec3 T = tIn - N * glm::dot(tIn, N);
    const float t2 = glm::dot(T, T);
    if (t2 > kEpsilonNormalize) {
        T *= 1.0f / std::sqrt(t2);
    } else {
        // Degenerate input — pick any tangent perpendicular to N.
        // Robust orthogonal-vector trick: cross with whichever world axis
        // is least aligned with N to avoid the parallel-vectors pathology.
        const vec3 axis = (std::abs(N.x) > 0.9f) ? vec3(0, 1, 0) : vec3(1, 0, 0);
        T = glm::normalize(glm::cross(axis, N));
    }

    // Bitangent: handedness · (N × T). The sign flips to match the
    // U,V parity that the asset pipeline encoded.
    const vec3 B = handedness * glm::cross(N, T);
    return TBNFrame{T, B, N};
}

// Convenience: rotate a tangent-space vector into world space.
inline vec3 tangentToWorld(const TBNFrame& f, const vec3& vTangent) {
    return f.T * vTangent.x + f.B * vTangent.y + f.N * vTangent.z;
}

// Convenience: rotate a world-space vector into tangent space.
// Inverse of tangentToWorld; for orthonormal frames the inverse is the
// transpose, so we just dot with each basis vector.
inline vec3 worldToTangent(const TBNFrame& f, const vec3& vWorld) {
    return vec3(glm::dot(vWorld, f.T),
                glm::dot(vWorld, f.B),
                glm::dot(vWorld, f.N));
}

}  // namespace mgfx::math
