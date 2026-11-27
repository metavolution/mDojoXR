#ifndef MGFX_MESH_VISIBILITY_GLSL
#define MGFX_MESH_VISIBILITY_GLSL

// Must match pbr::kFeatureFlagAlwaysRender. No pipeline or descriptor variant:
// the default path returns the original projection without changing its depth.
vec4 applyMeshVisibility(vec4 clip, uint featureFlags) {
    if ((featureFlags & 2u) != 0u && clip.w > 0.0) {
        // Vulkan uses [0,w] clip depth and LESS against a clear depth of 1.
        // Clamping to w itself would survive clipping but fail that depth test.
        // Leave eight float ULPs below 1: perspective division/interpolation
        // can round a one-ULP margin back to the cleared depth on real GPUs.
        // Near and side clipping, reflection planes and foreground depth remain.
        clip.z = min(clip.z, clip.w * uintBitsToFloat(0x3f7ffff8u));
    }
    return clip;
}

// Inline-unlit pushes use the feature word for exact material alpha. Their
// nonnegative emission strength reserves its sign for visibility (also at0).
// Keep this alternate encoding local to that existing compact material ABI.
uint inlineUnlitVisibilityFlags(float strength) {
    return (floatBitsToUint(strength) & 0x80000000u) != 0u ? 2u : 0u;
}

#endif
