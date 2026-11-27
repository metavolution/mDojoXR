// shaders/lib/postfx_sobel.glsl — Screen Space Sobel Edge Detection
//
// Extracts structural edges using the classic 3x3 Sobel operator applied to
// the scene's luminance. This creates a bold, stylized outline effect that
// complements other NPR styles like Cel Shading or Pencil Sketch.

#ifndef MGFX_POSTFX_SOBEL_GLSL
#define MGFX_POSTFX_SOBEL_GLSL

// Relies on luma() from tonemap.glsl or postfx_common.glsl
vec3 applySobel(vec3 color, vec2 uv, sampler2D hdrSampler, vec2 texelSize, float strength) {
    if (strength <= 0.0) return color;
    
    // 3x3 Sobel kernels
    // X:
    // -1  0  1
    // -2  0  2
    // -1  0  1
    //
    // Y:
    // -1 -2 -1
    //  0  0  0
    //  1  2  1
    
    vec3 lumaWeights = vec3(0.2126, 0.7152, 0.0722);
    
    float tl = dot(texture(hdrSampler, uv + vec2(-texelSize.x, -texelSize.y)).rgb, lumaWeights);
    float tc = dot(texture(hdrSampler, uv + vec2( 0.0,         -texelSize.y)).rgb, lumaWeights);
    float tr = dot(texture(hdrSampler, uv + vec2( texelSize.x, -texelSize.y)).rgb, lumaWeights);
    
    float cl = dot(texture(hdrSampler, uv + vec2(-texelSize.x,  0.0)).rgb, lumaWeights);
    float cr = dot(texture(hdrSampler, uv + vec2( texelSize.x,  0.0)).rgb, lumaWeights);
    
    float bl = dot(texture(hdrSampler, uv + vec2(-texelSize.x,  texelSize.y)).rgb, lumaWeights);
    float bc = dot(texture(hdrSampler, uv + vec2( 0.0,          texelSize.y)).rgb, lumaWeights);
    float br = dot(texture(hdrSampler, uv + vec2( texelSize.x,  texelSize.y)).rgb, lumaWeights);

    
    float gradX = -tl + tr - 2.0 * cl + 2.0 * cr - bl + br;
    float gradY = -tl - 2.0 * tc - tr + bl + 2.0 * bc + br;
    
    float edge = length(vec2(gradX, gradY));
    
    // Threshold and boost the edge
    edge = smoothstep(0.05, 0.2, edge);
    
    // We blend black over the original color based on edge strength
    vec3 edgeColor = vec3(0.0);
    return mix(color, edgeColor, edge * strength);
}

#endif // MGFX_POSTFX_SOBEL_GLSL
