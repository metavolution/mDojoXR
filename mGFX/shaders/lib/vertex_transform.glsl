// shaders/lib/vertex_transform.glsl — Shared Vertex Normal Cofactor, Skinning & Wind Helpers
//
// ============================================================================
// [EDUCATIONAL: Cofactor Adjugate Normal Transform & Safe Vertex Skinning]
// ----------------------------------------------------------------------------
// 1. Cofactor Adjugate Normal Transform (`transformWorldNormalCofactor`):
//    Normals are covectors and transform under a 3x3 linear model matrix M by
//    the inverse-transpose `(M^-1)^T = cof(M) / det(M)`, where `cof(M)` is the
//    3x3 cofactor matrix whose columns are the pairwise cross products of M's
//    columns:
//      cof0 = cross(c1, c2)
//      cof1 = cross(c2, c0)
//      cof2 = cross(c0, c1)
//    Because the fragment shader always normalizes `vWorldNormal` after raster
//    interpolation, only the sign of `det(M) = dot(c0, cof0)` (or dividing by
//    `det`) is needed to preserve orientation under reflections (`det < 0`),
//    completely eliminating the duplicate `determinant(M)` evaluation and full
//    9-element `transpose(inverse(M))` construction per vertex.
//
// 2. Zero-Weight Vertex Skinning Guard (`mgfxSafeSkinWeightFallback`):
//    Matches `shaders/skinning.comp` (Slice 35): if a malformed glTF vertex has
//    `dot(weights, vec4(1.0)) <= 1e-6`, the weighted sum of joint matrices is
//    `mat4(0.0)`, which would collapse the vertex to the local origin `(0,0,0,0)`
//    and zero its normal/tangent. Returning `true` when `weightSum <= 1e-6`
//    lets the caller fall back to `mat4(1.0)`.
//
// 3. Procedural Wind Foliage Sway (`applyFoliageWindOffset`):
//    Centralizes feature bit 8 (`kFeatureFlagWindSway = 256u`) across both main
//    and shadow vertex shaders to keep their displacement formulas aligned.
// ============================================================================

#ifndef MGFX_VERTEX_TRANSFORM_GLSL
#define MGFX_VERTEX_TRANSFORM_GLSL

#include "wind_frame.glsl"

vec3 transformWorldNormalCofactor(mat3 linearModel, vec3 localNormal, float eps) {
    vec3 c0 = linearModel[0];
    vec3 c1 = linearModel[1];
    vec3 c2 = linearModel[2];
    vec3 cof0 = cross(c1, c2);
    vec3 cof1 = cross(c2, c0);
    vec3 cof2 = cross(c0, c1);
    float det = dot(c0, cof0);
    if (abs(det) > eps) {
        float invDet = 1.0 / det;
        return (cof0 * localNormal.x + cof1 * localNormal.y + cof2 * localNormal.z) * invDet;
    }
    return linearModel * localNormal;
}

bool mgfxHasValidSkinWeights(vec4 weights) {
    float weightSum = weights.x + weights.y + weights.z + weights.w;
    return weightSum > 1e-6 && !isnan(weightSum) && !isinf(weightSum);
}

vec3 applyFoliageWindOffset(vec3 worldPos, float localPivotY, vec4 windParams,
                            bool gusts, float gustStrength) {
    return sampleWindFrame(worldPos, localPivotY, mat3(1.0), windParams.xyz,
                           windParams.w, gusts, gustStrength, false).position;
}

vec3 applyFoliageWindOffset(vec3 worldPos, float localPivotY, vec4 windParams) {
    return applyFoliageWindOffset(worldPos, localPivotY, windParams, false, 0.0);
}

#endif // MGFX_VERTEX_TRANSFORM_GLSL
