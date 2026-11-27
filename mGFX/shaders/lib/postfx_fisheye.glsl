// Phase 43.0 — Screen Space Fisheye Lens Distortion
#ifndef MGFX_POSTFX_FISHEYE_GLSL
#define MGFX_POSTFX_FISHEYE_GLSL

// Apply fisheye lens distortion to the UV coordinates
vec2 applyFisheye(vec2 uv, float strength) {
    // Convert UV to normalized device coordinates [-1, 1]
    vec2 ndc = uv * 2.0 - 1.0;
    
    // Distance from center
    float r = length(ndc);
    
    // Avoid division by zero, compute distortion factor
    // As r approaches 1, factor increases, pulling UVs inward
    float factor = 1.0 + strength * (r * r);
    
    // Distort and remap back to UV [0, 1]
    vec2 distortedUV = (ndc / factor) * 0.5 + 0.5;
    
    // clamp or wrap isn't explicitly done here because texture fetch mode handles out-of-bounds
    return distortedUV;
}

#endif // MGFX_POSTFX_FISHEYE_GLSL
