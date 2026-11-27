// Model-space shading frame shared by full and compact mesh instances.
// No bindings: positions, winding/culling and deformation remain caller-owned.
#ifndef MGFX_SHADERS_LIB_MESH_FRAME_GLSL
#define MGFX_SHADERS_LIB_MESH_FRAME_GLSL

float meshFrameMaxAbs(mat3 m) {
    vec3 a = max(max(abs(m[0]), abs(m[1])), abs(m[2]));
    return max(max(a.x, a.y), a.z);
}

void transformMeshFrame(mat3 linearModel, vec3 localNormal,
                        vec3 localTangent, float localHandedness,
                        out vec3 worldNormal, out vec4 worldTangent) {
    // Degenerate/nonfinite transforms have no unique surface normal. Keep a
    // deterministic local-frame fallback; this does not make their geometry valid.
    worldNormal = localNormal;
    worldTangent = vec4(localTangent, localHandedness);
    if (any(isnan(linearModel[0])) || any(isinf(linearModel[0])) ||
        any(isnan(linearModel[1])) || any(isinf(linearModel[1])) ||
        any(isnan(linearModel[2])) || any(isinf(linearModel[2]))) return;
    float scale = meshFrameMaxAbs(linearModel);
    if (scale == 0.0) return;
    // Divide componentwise, avoiding overflow in a reciprocal of tiny scale.
    mat3 m = mat3(linearModel[0] / scale, linearModel[1] / scale,
                  linearModel[2] / scale);
    mat3 cofactors = mat3(cross(m[1], m[2]), cross(m[2], m[0]),
                          cross(m[0], m[1]));
    float det = dot(m[0], cofactors[0]);
    if (det == 0.0) return;
    float orientation = det < 0.0 ? -1.0 : 1.0;
    // C = det(M) * inverse-transpose(M). Remove magnitude, retain sign:
    // the resulting normal differs from inverse-transpose only by a positive
    // instance-constant factor, preserving interpolation before fragment normalization.
    // A world-unit determinant epsilon incorrectly rejects small valid instances.
    float cofactorScale = meshFrameMaxAbs(cofactors);
    mat3 normalModel = mat3(cofactors[0] / cofactorScale,
                            cofactors[1] / cofactorScale,
                            cofactors[2] / cofactorScale);
    worldNormal = orientation * (normalModel * localNormal);
    // Tangents are vectors. Mirroring reverses the bitangent reconstructed
    // by cross(N,T), so carry the model orientation in the authored sign.
    float tangentSign = localHandedness < 0.0 ? -1.0 : 1.0;
    worldTangent = vec4(m * localTangent, tangentSign * orientation);
}

#endif
