// Linear RGBA8 means of UNIT tangent normals, explicitly tagged by the host.
// Ordinary direction maps must not use their filtered length as a variance.
// This bounded slope proxy is an adaptation of the experimental material path.
float normalMeanVariance(vec3 mean, float normalScale) {
#if !defined(MGFX_MESH_DIRECT_OUTPUT) || !MGFX_MESH_DIRECT_OUTPUT
    if (any(isnan(mean)) || any(isinf(mean)) || isnan(normalScale) || isinf(normalScale))
        return 0.5f;
#endif
    if (normalScale <= 0.0f) return 0.0f;

    // trace(Cov(n)) = 1 - |E[n]|^2. sqrt(3)/255 bounds signed-RGB
    // rounding; the small margin keeps quantized flat normals neutral.
    float meanLength = min(1.0f, length(mean) + 0.00681f);
    float variance = max(0.0f, 1.0f - meanLength * meanLength);
    float proxy;
    if (normalScale < 1.0f) {
        vec3 scaledMean = vec3(mean.x * normalScale, mean.y * normalScale, mean.z);
        proxy = variance * normalScale * normalScale / max(dot(scaledMean, scaledMean), 1e-6f);
    } else {
        // Dividing through by scale^2 avoids overflow for large authored scales.
        float z = mean.z / normalScale;
        proxy = variance / max(mean.x * mean.x + mean.y * mean.y + z * z, 1e-6f);
    }
    return clamp(proxy, 0.0f, 0.5f);
}

vec3 stableNormalMean(vec3 mean) {
    // Cancellation is legal: do not turn encoded center noise into a diagonal.
    // The independently retained variance still broadens the specular lobe.
#if !defined(MGFX_MESH_DIRECT_OUTPUT) || !MGFX_MESH_DIRECT_OUTPUT
    if (any(isnan(mean)) || any(isinf(mean))) return vec3(0.0f, 0.0f, 1.0f);
#endif
    return dot(mean, mean) > 1e-4f ? mean : vec3(0.0f, 0.0f, 1.0f);
}

vec3 scaledTangentNormal(vec3 normal, float scale) {
    // This vector is normalized after the TBN transform. Above unit scale,
    // divide the entire usual (xy * scale, z) vector by scale first, keeping
    // its direction without overflowing the transform or squared length.
#if !defined(MGFX_MESH_DIRECT_OUTPUT) || !MGFX_MESH_DIRECT_OUTPUT
    if (isnan(scale) || isinf(scale)) return vec3(0.0f, 0.0f, 1.0f);
#endif
    if (scale > 1.0f) {
        vec3 scaled = vec3(normal.x, normal.y, normal.z / scale);
        float largest = max(max(abs(scaled.x), abs(scaled.y)), abs(scaled.z));
        // Keep a pure +Z (including cancellation fallback) out of the
        // subnormal range before the downstream length calculation.
        return largest > 0.0f ? scaled / largest : normal;
    }
    return vec3(normal.x * max(scale, 0.0f), normal.y * max(scale, 0.0f), normal.z);
}
