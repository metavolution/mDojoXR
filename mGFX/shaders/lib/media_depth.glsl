#ifndef MGFX_MEDIA_DEPTH_GLSL
#define MGFX_MEDIA_DEPTH_GLSL

// Renderer-only geometry: finite forward-Z [0,1] depth, near-plane ray origins
// and world-distance clipping shared by otherwise independent optical models.
bool intersectMediaBox(vec3 ro, vec3 rd, vec3 boxMin, vec3 boxMax,
                       out float tNear, out float tFar) {
    tNear = 0.0;
    tFar = 3.402823e38;
    for (int axis = 0; axis < 3; ++axis) {
        // Exact parallel rays must not acquire an invented positive direction.
        // Direct division also avoids 0 * infinity at a boundary for tiny rd.
        if (rd[axis] == 0.0) {
            if (ro[axis] < boxMin[axis] || ro[axis] > boxMax[axis]) return false;
            continue;
        }
        float a = (boxMin[axis] - ro[axis]) / rd[axis];
        float b = (boxMax[axis] - ro[axis]) / rd[axis];
        tNear = max(tNear, min(a, b));
        tFar = min(tFar, max(a, b));
        if (tFar <= tNear) return false;
    }
    return tFar > tNear;
}

bool reconstructMediaWorldPoint(mat4 invViewProjection, vec2 uv, float depth, out vec3 point) {
    vec4 h = invViewProjection * vec4(uv * 2.0 - 1.0, depth, 1.0);
    if (any(isnan(h)) || any(isinf(h)) || abs(h.w) < 1.0e-7) return false;
    point = h.xyz / h.w; // Preserve the signed homogeneous coordinate.
    return !any(isnan(point)) && !any(isinf(point));
}

bool mediaWorldRay(mat4 invViewProjection, vec2 uv, float depth, out vec3 origin,
                   out vec3 direction, out float visibleDistance) {
    if (isnan(depth) || isinf(depth) || depth < 0.0 || depth > 1.0) return false;
    vec3 farPoint;
    if (!reconstructMediaWorldPoint(invViewProjection, uv, 0.0, origin) ||
        !reconstructMediaWorldPoint(invViewProjection, uv, 1.0, farPoint)) return false;
    // Near-plane origins work for both perspective and orthographic views.
    // All clipping distances below use this same ray origin and world units.
    vec3 span = farPoint - origin;
    float spanLength = length(span);
    if (isnan(spanLength) || isinf(spanLength) || spanLength <= 1.0e-6) return false;
    direction = span / spanLength;
    visibleDistance = spanLength;
    if (depth < 1.0) { // The renderer's forward-Z clear value is the far plane.
        vec3 surface;
        if (!reconstructMediaWorldPoint(invViewProjection, uv, depth, surface)) return false;
        visibleDistance = dot(surface - origin, direction);
        if (isnan(visibleDistance) || isinf(visibleDistance)) return false;
        visibleDistance = clamp(visibleDistance, 0.0, spanLength);
    }
    return true;
}

// Depth and ray reconstruction use the very same texel center. Filtering across
// silhouettes would invent an occluder, so depth is fetched without interpolation.
bool visibleMediaRay(mat4 invViewProjection, sampler2D opaqueDepth, vec2 uv,
                     out vec3 origin, out vec3 direction, out float visibleDistance) {
    ivec2 extent = textureSize(opaqueDepth, 0);
    ivec2 pixel = clamp(ivec2(uv * vec2(extent)), ivec2(0), extent - 1);
    vec2 depthUV = (vec2(pixel) + 0.5) / vec2(extent);
    float depth = texelFetch(opaqueDepth, pixel, 0).r;
    return mediaWorldRay(invViewProjection, depthUV, depth,
                         origin, direction, visibleDistance);
}

#endif
