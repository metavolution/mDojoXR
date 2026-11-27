// Phase 63.0 — Screen Space CRT Phosphor Mask Stylization Effect
#ifndef MGFX_SHADERS_LIB_POSTFX_PHOSPHORMASK_GLSL
#define MGFX_SHADERS_LIB_POSTFX_PHOSPHORMASK_GLSL

vec3 applyPhosphorMask(vec3 color, vec2 fragCoord, float strength, float scale) {
    if (strength <= 0.0) return color;
    
    // Create an Aperture Grille / Shadow Mask pattern
    vec2 pos = fragCoord * scale;
    
    // Simple RGB slot mask pattern
    int x = int(mod(pos.x, 3.0));
    vec3 mask = vec3(0.0);
    if (x == 0) mask = vec3(1.0, 0.0, 0.0);
    else if (x == 1) mask = vec3(0.0, 1.0, 0.0);
    else mask = vec3(0.0, 0.0, 1.0);
    
    // Add scanline darkening vertically
    float y = mod(pos.y, 3.0);
    if (y < 1.0) mask *= 0.7; // subtle dark line
    
    // Boost the mask brightness to preserve overall image energy 
    // (since we're multiplying by 0 mostly)
    mask *= 2.5;
    
    vec3 phosphorColor = color * mask;
    return mix(color, phosphorColor, strength);
}

#endif // MGFX_SHADERS_LIB_POSTFX_PHOSPHORMASK_GLSL
