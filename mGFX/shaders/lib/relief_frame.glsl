// Shading frame for makeDenseGrid's XY relief: (x,y) = 2*(u,v)-1.
// Samples/gradients are supplied by the caller; no bindings or field mutation.
#ifndef MGFX_SHADERS_LIB_RELIEF_FRAME_GLSL
#define MGFX_SHADERS_LIB_RELIEF_FRAME_GLSL

void buildReliefMeshFrame(vec2 texelSize, float heightScale,
                          float h_l, float h_r, float h_d, float h_u,
                          vec2 poincareGradient, bool flattenedDisk,
                          out vec3 localNormal, out vec3 localTangent) {
    localNormal = vec3(0.0, 0.0, 1.0);
    localTangent = vec3(1.0, 0.0, 0.0);
    // Outside the disk the position shader explicitly sets Z to zero.
    if (flattenedDisk) return;

    // A central difference spans two texels in UV, and the grid has two local
    // units per UV unit: deltaX/Y = 4*texelSize. The cap gradient is already
    // measured per local unit, so multiply it by this same footprint.
    vec2 localSpan = 4.0 * texelSize;
    vec3 dx = vec3(localSpan.x, 0.0,
                   (h_r - h_l) * heightScale + localSpan.x * poincareGradient.x);
    vec3 dy = vec3(0.0, localSpan.y,
                   (h_u - h_d) * heightScale + localSpan.y * poincareGradient.y);
    localNormal = normalize(cross(dx, dy));
    // Normal maps and material response need the displaced +U direction too.
    localTangent = normalize(dx);
}

#endif
