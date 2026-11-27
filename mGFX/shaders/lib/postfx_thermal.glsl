// shaders/lib/postfx_thermal.glsl — Thermal Vision Post-Process Effect
// Phase 23.0

#ifndef MGFX_SHADERS_LIB_POSTFX_THERMAL_GLSL
#define MGFX_SHADERS_LIB_POSTFX_THERMAL_GLSL

vec3 applyThermalVision(vec3 color, vec2 uv, float centerDepth) {
    if (settings.thermalVisionStrength <= 0.0) return color;
    
    // Convert linear HDR color to an estimated perceived luminance (heat source proxy).
    float lum = dot(color, vec3(0.2126, 0.7152, 0.0722));
    
    // Objects closer to the camera are generally slightly warmer to give depth structure.
    // Convert depth buffer value to a 0-1 linear depth estimation (very approximate).
    float linearDepth = 1.0 - centerDepth; // Since it's reversed Z or at least high value at far plane
    
    // Noise to simulate sensor grain
    float noise = fract(sin(dot(uv, vec2(12.9898, 78.233)) + settings.time) * 43758.5453);
    
    // Heat value combines luminance and depth, bounded by the uniform temps.
    float baseHeat = clamp(lum * 0.7 + linearDepth * 0.3, 0.0, 1.0);
    
    // Scale heat according to the min/max temperature range requested.
    // (This acts as contrast/brightness on the thermal signal)
    float heat = smoothstep(settings.thermalVisionMinTemp, settings.thermalVisionMaxTemp, baseHeat);
    
    // Add sensor noise
    heat = clamp(heat + (noise - 0.5) * 0.05, 0.0, 1.0);
    
    // Define the heatmap gradient colors (Linear space)
    vec3 colDeepBlue = vec3(0.0, 0.0, 0.5);
    vec3 colPurple   = vec3(0.5, 0.0, 0.5);
    vec3 colRed      = vec3(1.0, 0.0, 0.0);
    vec3 colYellow   = vec3(1.0, 1.0, 0.0);
    vec3 colWhite    = vec3(1.0, 1.0, 1.0);
    
    // Build the gradient curve
    vec3 thermalColor;
    if (heat < 0.25) {
        thermalColor = mix(colDeepBlue, colPurple, heat / 0.25);
    } else if (heat < 0.5) {
        thermalColor = mix(colPurple, colRed, (heat - 0.25) / 0.25);
    } else if (heat < 0.75) {
        thermalColor = mix(colRed, colYellow, (heat - 0.5) / 0.25);
    } else {
        thermalColor = mix(colYellow, colWhite, (heat - 0.75) / 0.25);
    }
    
    // Mix the final thermal output
    return mix(color, thermalColor, settings.thermalVisionStrength);
}

#endif // MGFX_SHADERS_LIB_POSTFX_THERMAL_GLSL
