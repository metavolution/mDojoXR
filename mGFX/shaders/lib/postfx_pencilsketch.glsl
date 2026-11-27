// Phase 53.0 — Screen Space Pencil Sketch Stylization Effect

#ifndef MGFX_SHADERS_LIB_POSTFX_PENCILSKETCH_GLSL
#define MGFX_SHADERS_LIB_POSTFX_PENCILSKETCH_GLSL

float rand_pencil(vec2 n) { 
    return fract(sin(dot(n, vec2(12.9898, 4.1414))) * 43758.5453);
}

float noise_pencil(vec2 p) {
    vec2 ip = floor(p);
    vec2 u = fract(p);
    u = u*u*(3.0-2.0*u);
    float res = mix(
        mix(rand_pencil(ip), rand_pencil(ip+vec2(1.0,0.0)), u.x),
        mix(rand_pencil(ip+vec2(0.0,1.0)), rand_pencil(ip+vec2(1.0,1.0)), u.x), u.y);
    return res*res;
}

vec3 applyPencilSketch(vec3 color, vec2 uv, vec2 texelSize, float strength, float resolution) {
    if (strength <= 0.0) return color;
    
    // Sobel edge detection on luminance
    float luma1 = dot(texture(hdrColor, uv + vec2(-texelSize.x, -texelSize.y)).rgb, vec3(0.299, 0.587, 0.114));
    float luma2 = dot(texture(hdrColor, uv + vec2(0.0, -texelSize.y)).rgb, vec3(0.299, 0.587, 0.114));
    float luma3 = dot(texture(hdrColor, uv + vec2(texelSize.x, -texelSize.y)).rgb, vec3(0.299, 0.587, 0.114));
    float luma4 = dot(texture(hdrColor, uv + vec2(-texelSize.x, 0.0)).rgb, vec3(0.299, 0.587, 0.114));
    float luma6 = dot(texture(hdrColor, uv + vec2(texelSize.x, 0.0)).rgb, vec3(0.299, 0.587, 0.114));
    float luma7 = dot(texture(hdrColor, uv + vec2(-texelSize.x, texelSize.y)).rgb, vec3(0.299, 0.587, 0.114));
    float luma8 = dot(texture(hdrColor, uv + vec2(0.0, texelSize.y)).rgb, vec3(0.299, 0.587, 0.114));
    float luma9 = dot(texture(hdrColor, uv + vec2(texelSize.x, texelSize.y)).rgb, vec3(0.299, 0.587, 0.114));
    
    float x = luma1 + 2.0 * luma4 + luma7 - luma3 - 2.0 * luma6 - luma9;
    float y = luma1 + 2.0 * luma2 + luma3 - luma7 - 2.0 * luma8 - luma9;
    float edge = sqrt(x*x + y*y);
    
    // Pencil stroke noise
    vec2 noiseUV = uv * resolution;
    // Directional smear
    float n = noise_pencil(noiseUV + vec2(noiseUV.x + noiseUV.y)) * 0.5 + 
              noise_pencil(noiseUV * 2.0 - vec2(noiseUV.x - noiseUV.y)) * 0.5;
              
    // Combine
    float sketch = 1.0 - clamp(edge * 5.0, 0.0, 1.0);
    sketch *= mix(0.8, 1.2, n);
    sketch = clamp(sketch, 0.0, 1.0);
    
    vec3 sketchColor = vec3(sketch) * vec3(0.95, 0.95, 0.9); // Slight paper tint
    
    // Mix with original image luma for shading
    float origLuma = dot(color, vec3(0.299, 0.587, 0.114));
    sketchColor *= mix(0.3, 1.0, origLuma);
    
    return mix(color, sketchColor, strength);
}

#endif // MGFX_SHADERS_LIB_POSTFX_PENCILSKETCH_GLSL
