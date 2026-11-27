// shaders/lib/postfx_ascii.glsl — ASCII Art Post-Process Effect

#ifndef POSTFX_ASCII_GLSL
#define POSTFX_ASCII_GLSL

// Returns the luminance of a color
float getLuminance(vec3 color) {
    return dot(color, vec3(0.299, 0.587, 0.114));
}

vec3 applyAsciiArt(vec3 originalColor, vec2 uv, sampler2D hdrColor, float charSize) {
    if (charSize <= 1.0) return originalColor;
    
    vec2 resolution = vec2(textureSize(hdrColor, 0));
    vec2 pixelPos = uv * resolution;
    
    // Block center
    vec2 blockCenter = floor(pixelPos / charSize) * charSize + (charSize * 0.5);
    vec2 blockUV = blockCenter / resolution;
    
    // Sample the color at the center of the block
    vec3 blockColor = texture(hdrColor, blockUV).rgb;
    float luma = getLuminance(blockColor);
    
    // Convert local position to [-1, 1]
    vec2 localPos = (pixelPos - floor(pixelPos / charSize) * charSize) / charSize;
    localPos = localPos * 2.0 - 1.0; 
    
    float intensity = 0.0;
    // 10 tiers of ASCII density based on luminance
    int charIndex = int(clamp(luma * 10.0, 0.0, 9.0));
    
    // Procedural generation of basic ASCII-like shapes
    if (charIndex == 1) { // .
        intensity = length(localPos) < 0.15 ? 1.0 : 0.0;
    } else if (charIndex == 2) { // :
        intensity = (abs(localPos.x) < 0.15 && (abs(localPos.y - 0.4) < 0.15 || abs(localPos.y + 0.4) < 0.15)) ? 1.0 : 0.0;
    } else if (charIndex == 3) { // -
        intensity = (abs(localPos.y) < 0.15 && abs(localPos.x) < 0.6) ? 1.0 : 0.0;
    } else if (charIndex == 4) { // =
        intensity = (abs(localPos.x) < 0.6 && (abs(localPos.y - 0.3) < 0.15 || abs(localPos.y + 0.3) < 0.15)) ? 1.0 : 0.0;
    } else if (charIndex == 5) { // +
        intensity = ((abs(localPos.y) < 0.15 && abs(localPos.x) < 0.6) || (abs(localPos.x) < 0.15 && abs(localPos.y) < 0.6)) ? 1.0 : 0.0;
    } else if (charIndex == 6) { // *
        float cross1 = ((abs(localPos.y) < 0.15 && abs(localPos.x) < 0.6) || (abs(localPos.x) < 0.15 && abs(localPos.y) < 0.6)) ? 1.0 : 0.0;
        float diag1 = (abs(localPos.x - localPos.y) < 0.15 && abs(localPos.x) < 0.5) ? 1.0 : 0.0;
        float diag2 = (abs(localPos.x + localPos.y) < 0.15 && abs(localPos.x) < 0.5) ? 1.0 : 0.0;
        intensity = max(cross1, max(diag1, diag2));
    } else if (charIndex == 7) { // []
        intensity = (max(abs(localPos.x), abs(localPos.y)) < 0.6 && max(abs(localPos.x), abs(localPos.y)) > 0.3) ? 1.0 : 0.0;
    } else if (charIndex == 8) { // #
        intensity = ((abs(localPos.x - 0.3) < 0.15 || abs(localPos.x + 0.3) < 0.15) && abs(localPos.y) < 0.7) || 
                    ((abs(localPos.y - 0.3) < 0.15 || abs(localPos.y + 0.3) < 0.15) && abs(localPos.x) < 0.7) ? 1.0 : 0.0;
    } else if (charIndex == 9) { // @ / Full block
        intensity = max(abs(localPos.x), abs(localPos.y)) < 0.7 ? 1.0 : 0.0;
    }
    
    // Tint the ASCII character with the block color, preserving color
    vec3 result = blockColor * intensity;
    
    // Increase intensity for retro glowing phosphor feel
    return result * 1.5;
}

#endif // POSTFX_ASCII_GLSL
