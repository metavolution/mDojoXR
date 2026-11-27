// lib/postfx_matrixrain.glsl
// Phase 47.0 - Screen Space Matrix Digital Rain Stylization Effect

float matrixRand(vec2 co) {
    return fract(sin(dot(co.xy ,vec2(12.9898,78.233))) * 43758.5453);
}

vec3 applyMatrixRain(vec3 color, vec2 uv, float strength, float speed, float density, float time) {
    // Scale UV by density (number of columns)
    vec2 gridUV = uv * density;
    gridUV.y *= 0.6; // Aspect ratio adjustment
    
    // Column index
    float col = floor(gridUV.x);
    
    // Random parameters per column
    float colRand1 = matrixRand(vec2(col, 0.0));
    float colRand2 = matrixRand(vec2(col, 1.0));
    
    // Fall speed and offset per column
    float fallSpeed = speed * (1.0 + 2.0 * colRand1);
    float offset = colRand2 * 100.0;
    
    // Animate Y position downwards
    // Since UV y is 0 at top and 1 at bottom, adding time makes it fall
    float y = gridUV.y - offset + fallSpeed * time;
    
    // Character row index
    float row = floor(y);
    
    // Character brightness based on fractional part of Y
    float brightness = fract(y);
    
    // Fade out characters that are further up the trail
    float trailLength = 5.0 + 15.0 * matrixRand(vec2(col, 2.0));
    float fade = 1.0 - fract(y / trailLength);
    
    // Combine brightness and fade
    // Sharp cutoff for the leading character, fading tail
    float charBrightness = smoothstep(0.4, 0.8, brightness) * fade;
    
    // Head of the trail is brighter and whiter
    float head = smoothstep(0.95, 1.0, brightness) * smoothstep(0.0, 0.1, fract(y / trailLength));
    
    // Random character flicker
    float flicker = matrixRand(vec2(col, row + floor(time * 15.0)));
    charBrightness *= 0.6 + 0.4 * flicker;
    
    // Matrix Green color
    vec3 rainColor = vec3(0.1, 1.0, 0.2) * charBrightness;
    rainColor += vec3(0.8, 1.0, 0.8) * head; // White head
    
    // Map underlying image luminance to rain intensity
    float luma = dot(color, vec3(0.2126, 0.7152, 0.0722));
    rainColor *= (0.1 + 0.9 * luma); // Darker areas have less rain
    
    // Add a dark background tint behind the rain
    vec3 tintedBg = color * vec3(0.2, 0.4, 0.2) * luma;
    
    // Composite
    vec3 finalColor = tintedBg + rainColor;
    
    return mix(color, finalColor, strength);
}
