#ifndef MGFX_CLUSTER_DEPTH_GLSL
#define MGFX_CLUSTER_DEPTH_GLSL

// CPU ClusterDepth.h publishes this logarithmic partition from the frozen
// camera clips. Both culling bounds and fragment lookup use its coefficients.
const uint kClusterDepthSlices = 24u;

bool clusterDepthMappingValid(vec2 scaleBias) {
    return !any(isnan(scaleBias)) && !any(isinf(scaleBias)) && scaleBias.x > 0.0;
}

float clusterDepthBoundary(uint boundary, vec2 scaleBias) {
    return exp2((float(boundary) - scaleBias.y) / scaleBias.x);
}

uint clusterDepthSlice(float viewDepth, vec2 scaleBias) {
    if (isnan(viewDepth) || isinf(viewDepth) || viewDepth <= 0.0) return 0u;
    float coordinate = log2(viewDepth) * scaleBias.x + scaleBias.y;
    // Converting a negative/out-of-range float to uint before clamping is
    // undefined. Near-camera and beyond-far fragments select the end slices.
    return uint(clamp(floor(coordinate), 0.0, float(kClusterDepthSlices - 1u)));
}

#endif
