// Shared presentation basis for kinetic sculpture instances.
// Callers own unit up, signed stretch, translation and any later deformation.
#ifndef MGFX_SHADERS_LIB_KINETIC_FRAME_GLSL
#define MGFX_SHADERS_LIB_KINETIC_FRAME_GLSL

void kineticInstanceBasis(vec3 up, out vec3 right, out vec3 forward) {
    // Finite unit up is required. Near either vertical pole, world X is a
    // safe reference, but must be projected off up to avoid a sheared frame.
    vec3 rightCandidate = abs(up.y) > 0.999
        ? vec3(1.0, 0.0, 0.0) - up * up.x
        : cross(vec3(0.0, 1.0, 0.0), up);
    right = normalize(rightCandidate);
    // For columns (right, up, forward), this order gives determinant +1.
    // cross(up,right) would reflect every positive-scale prototype instead.
    forward = cross(right, up);
}

#endif
