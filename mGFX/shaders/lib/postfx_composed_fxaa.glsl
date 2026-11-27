// Bounded FXAA on the complete display-linear composition. The input is a
// single-mip, clamp-to-edge image; every tap uses the same composed signal.
#ifndef MGFX_SHADERS_LIB_POSTFX_COMPOSED_FXAA_GLSL
#define MGFX_SHADERS_LIB_POSTFX_COMPOSED_FXAA_GLSL

float composedFxaaLuma(vec3 c) {
    // Perceptual proxy for edge selection only; RGB filtering stays linear.
    return sqrt(max(dot(c, vec3(0.2126, 0.7152, 0.0722)), 0.0));
}

vec3 composedFxaa(vec2 uv) {
    vec3 center = textureLod(composedColor, uv, 0.0).rgb;
    if (settings.fxaaStrength <= 0.0) return center;
    vec2 texel = 1.0 / vec2(textureSize(composedColor, 0));
    vec3 n = textureLod(composedColor, uv + vec2(0.0, -texel.y), 0.0).rgb;
    vec3 s = textureLod(composedColor, uv + vec2(0.0, texel.y), 0.0).rgb;
    vec3 e = textureLod(composedColor, uv + vec2(texel.x, 0.0), 0.0).rgb;
    vec3 w = textureLod(composedColor, uv + vec2(-texel.x, 0.0), 0.0).rgb;
    float lc = composedFxaaLuma(center);
    float ln = composedFxaaLuma(n), ls = composedFxaaLuma(s);
    float le = composedFxaaLuma(e), lw = composedFxaaLuma(w);
    float lo = min(lc, min(min(ln, ls), min(le, lw)));
    float hi = max(lc, max(max(ln, ls), max(le, lw)));
    float range = hi - lo;
    if (range <= max(max(settings.fxaaEdgeThresholdMin, hi * settings.fxaaEdgeThreshold), 0.0))
        return center;

    bool vertical = abs(ln + ls - 2.0 * lc) >= abs(lw + le - 2.0 * lc);
    float a = vertical ? ln : lw;
    float b = vertical ? ls : le;
    vec2 axis = vertical ? vec2(0.0, texel.y) : vec2(texel.x, 0.0);
    vec2 offset = abs(a - lc) > abs(b - lc) ? -0.5 * axis : 0.5 * axis;
    vec3 edge = textureLod(composedColor, uv + offset, 0.0).rgb;
    float sub = clamp(abs(0.25 * (ln + ls + le + lw) - lc) / max(range, 1e-5), 0.0, 1.0);
    sub = sub * sub * (3.0 - 2.0 * sub) * clamp(settings.fxaaSubpix, 0.0, 1.0);
    vec3 filtered = mix(edge, 0.25 * (n + s + e + w), sub);
    return mix(center, filtered, clamp(settings.fxaaStrength, 0.0, 1.0));
}

#endif
