// shaders/lib/postfx_kuwahara.glsl
// Phase 10.0 — Kuwahara Filter (Painterly Effect)
// Included in post.frag

#ifndef MGFX_SHADERS_LIB_POSTFX_KUWAHARA_GLSL
#define MGFX_SHADERS_LIB_POSTFX_KUWAHARA_GLSL

vec3 applyKuwahara(vec2 uv) {
    if (settings.kuwaharaStrength <= 0.0 || settings.kuwaharaRadius <= 0.0) return vec3(0.0);
    
    vec2 texelSize = 1.0 / vec2(textureSize(hdrColor, 0));
    int r = int(settings.kuwaharaRadius);
    
    vec3 m[4];
    vec3 s[4];
    for (int k = 0; k < 4; ++k) {
        m[k] = vec3(0.0);
        s[k] = vec3(0.0);
    }
    
    int n = (r + 1) * (r + 1);
    
    // Region 0: top-right
    for (int j = 0; j <= r; ++j) {
        for (int i = 0; i <= r; ++i) {
            vec3 c = sanitizeLinear(texture(hdrColor, uv + vec2(i, j) * texelSize).rgb);
            m[0] += c;
            s[0] += c * c;
        }
    }
    
    // Region 1: bottom-right
    for (int j = -r; j <= 0; ++j) {
        for (int i = 0; i <= r; ++i) {
            vec3 c = sanitizeLinear(texture(hdrColor, uv + vec2(i, j) * texelSize).rgb);
            m[1] += c;
            s[1] += c * c;
        }
    }
    
    // Region 2: bottom-left
    for (int j = -r; j <= 0; ++j) {
        for (int i = -r; i <= 0; ++i) {
            vec3 c = sanitizeLinear(texture(hdrColor, uv + vec2(i, j) * texelSize).rgb);
            m[2] += c;
            s[2] += c * c;
        }
    }
    
    // Region 3: top-left
    for (int j = 0; j <= r; ++j) {
        for (int i = -r; i <= 0; ++i) {
            vec3 c = sanitizeLinear(texture(hdrColor, uv + vec2(i, j) * texelSize).rgb);
            m[3] += c;
            s[3] += c * c;
        }
    }
    
    float min_sigma2 = 1e+8;
    vec3 returnColor = vec3(0.0);
    
    for (int k = 0; k < 4; ++k) {
        m[k] /= float(n);
        s[k] = abs(s[k] / float(n) - m[k] * m[k]);
        float sigma2 = s[k].r + s[k].g + s[k].b;
        if (sigma2 < min_sigma2) {
            min_sigma2 = sigma2;
            returnColor = m[k];
        }
    }
    
    return returnColor;
}

#endif // MGFX_SHADERS_LIB_POSTFX_KUWAHARA_GLSL
