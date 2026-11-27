// shaders/lib/postfx_emboss.glsl
// Phase 59.0 — Screen Space Emboss Stylization Effect
// Applies a directional edge-detection kernel (Sobel-like but diagonal)
// to create a 3D relief / stamped appearance.

vec3 applyEmboss(vec3 color, vec2 uv, vec2 texelSize, float strength) {
    // 3x3 Emboss kernel:
    // [-2, -1,  0]
    // [-1,  1,  1]
    // [ 0,  1,  2]
    
    // We sample the luminance of surrounding pixels
    float luma_tl = dot(texture(hdrColor, uv + vec2(-texelSize.x, -texelSize.y)).rgb, vec3(0.299, 0.587, 0.114));
    float luma_tc = dot(texture(hdrColor, uv + vec2(0.0, -texelSize.y)).rgb, vec3(0.299, 0.587, 0.114));
    float luma_tr = dot(texture(hdrColor, uv + vec2(texelSize.x, -texelSize.y)).rgb, vec3(0.299, 0.587, 0.114));
    
    float luma_ml = dot(texture(hdrColor, uv + vec2(-texelSize.x, 0.0)).rgb, vec3(0.299, 0.587, 0.114));
    float luma_mc = dot(color, vec3(0.299, 0.587, 0.114));
    float luma_mr = dot(texture(hdrColor, uv + vec2(texelSize.x, 0.0)).rgb, vec3(0.299, 0.587, 0.114));
    
    float luma_bl = dot(texture(hdrColor, uv + vec2(-texelSize.x, texelSize.y)).rgb, vec3(0.299, 0.587, 0.114));
    float luma_bc = dot(texture(hdrColor, uv + vec2(0.0, texelSize.y)).rgb, vec3(0.299, 0.587, 0.114));
    float luma_br = dot(texture(hdrColor, uv + vec2(texelSize.x, texelSize.y)).rgb, vec3(0.299, 0.587, 0.114));

    float res = 0.0;
    res -= luma_tl * 2.0;
    res -= luma_tc * 1.0;
    // res += luma_tr * 0.0;
    
    res -= luma_ml * 1.0;
    res += luma_mc * 1.0;
    res += luma_mr * 1.0;
    
    // res += luma_bl * 0.0;
    res += luma_bc * 1.0;
    res += luma_br * 2.0;
    
    // Shift by 0.5 to make flat areas gray (128/255)
    vec3 embossColor = vec3(res + 0.5);
    
    // Mix with original color based on strength. 
    // We can also retain some original color for a colored emboss
    vec3 finalEmboss = mix(vec3(0.5), embossColor, 1.0);
    
    return mix(color, finalEmboss, strength);
}
