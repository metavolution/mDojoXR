// lib/postfx_pixelsort.glsl

// Screen Space Pixel Sorting Stylization
// Samples the hdrSampler vertically based on a pseudo-random length.
// We approximate a pixel sort by displacing UVs downwards if their luminance exceeds a threshold.

float lumaSort(vec3 color) {
    return dot(color, vec3(0.299, 0.587, 0.114));
}

float randSort(vec2 co) {
    return fract(sin(dot(co.xy ,vec2(12.9898,78.233))) * 43758.5453);
}

vec3 applyPixelSort(vec3 color, vec2 uv, float strength, float threshold) {
    float lum = lumaSort(color);
    if (lum > threshold) {
        // Pseudo-random downward stretch based on the x coordinate
        float offset = randSort(vec2(uv.x, 0.0)) * strength * 0.1;
        // Sample above this pixel to "drag" bright pixels down
        vec2 sortUV = uv - vec2(0.0, offset);
        // Clamp to avoid wrap around
        sortUV.y = max(sortUV.y, 0.0);
        
        vec3 sampledColor = texture(hdrColor, sortUV).rgb;
        float sampledLum = lumaSort(sampledColor);
        if (sampledLum > threshold) {
            return mix(color, sampledColor, strength);
        }
    }
    return color;
}
